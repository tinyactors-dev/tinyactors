// The pilot's runner: node verify/pilot/run.mjs verify/targets/pilot-<name>.xml [--dry-run]
//
// Runs the verifier against a third party's production deployment, observing
// only what needs no sign-in (phase A of verify/pilot/PHASES.md). It differs
// from verify/run.mjs in what a real, foreign target needs:
//
//  - every request goes through PoliteNetwork (verify/pilot/network.mjs): a
//    generic User-Agent, one request a second per host, a budget per host, a
//    stop when a host refuses or rate-limits, a log of every exchange;
//  - the network path is checked first: when a TLS proxy intercepts it, the
//    transport claims are judged not-observable (pilot-path) instead of being
//    judged on the proxy's TLS (server-transport);
//  - a plan per pilot, of verify/charts' charts that are safe without sign-in
//    and the pilot's own charts (verify/pilot/charts), which make one request
//    per case and never follow a redirect;
//  - two more verdicts: needs-sign-in (the check is deferred past a sign-in
//    phase A does not perform), and a debatable mark on a verdict a reasonable
//    reading of the specification could reverse; and observations, for what
//    the run saw about requirements the claim registry does not hold.
//
// It writes evidence/verify-<name>.xml (the ledger's format, plus the pilot's
// statuses and observations), build/verify/<name>.html, the request log
// verify/pilot/log/<name>.jsonl and build/verify/<name>.json (the verdicts and
// context, for a later run: pilot-amp reads pilot-claude-cimd's client document).
// A live run also records every reply (verify/pilot/log/<name>.recording.json);
// --replay judges that recording again with the current charts and sends
// nothing, so a judgement fixed after a run costs the target no request.
import {execFileSync} from 'node:child_process';
import {existsSync, mkdirSync, readFileSync, writeFileSync} from 'node:fs';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {compileCharts, Host} from '@tinyactors/node';
import {readTarget, chartClaims} from '../run.mjs';
import {loadContracts, messageSchema, validate} from '../contract.mjs';
import {sxmlPath} from '../../toolchain.mjs';
import {httpProbe, tlsProbe, cryptoProbe, clockProbe} from '../probes.mjs';
import {PoliteNetwork, ReplayNetwork, USER_AGENT} from './network.mjs';

const here = fileURLToPath(new URL('.', import.meta.url));
const verifyDirectory = resolve(here, '..');
const project = resolve(verifyDirectory, '..');

// Each pilot: the hosts it may reach with their budgets (the brief's limits,
// with room left: ~150 for Amp's two hosts, 20 for claude.ai, across every run
// of the pilot), the hosts whose path is checked, and the plan.
export const PILOTS = {
  'pilot-amp': {
    budgets: {'auth.ampcode.com': 60, 'ampcode.com': 20},
    paths: ['auth.ampcode.com', 'ampcode.com'],
    plan: ['server-discovery', 'pilot-resource', 'pilot-mcp-discovery', 'pilot-authorization', 'pilot-endpoints'],
    // Claims of these applicabilities are what a complete verification judges.
    applicability: ['authorization-server', 'authorization-server-resource-server', 'authorization-server-introspection', 'transport-contract', 'openid-provider', 'resource-server', 'mcp-resource-server'],
    previous: 'pilot-claude-cimd',
  },
  'pilot-claude-cimd': {
    budgets: {'claude.ai': 6},
    paths: ['claude.ai'],
    plan: ['pilot-client-document'],
    applicability: ['client-metadata-publisher'],
  },
};

const STATUS_ORDER = ['failed', 'passed', 'needs-sign-in', 'not-observable', 'not-claimed'];
const CHART_TIMEOUT_MS = 240000;

// Verdicts of verify/charts that say "no token was issued" are, in a run that
// signs in nowhere, verdicts that need sign-in.
const SIGN_IN_REASONS = /no access token was issued|no token was issued|needs a token|no refresh token|no code was issued/i;

function chartFile(name) {
  const pilot = join(here, 'charts', name + '.scxml');
  return existsSync(pilot) ? pilot : join(verifyDirectory, 'charts', name + '.scxml');
}
// pilot-common.js is served with server-common.js in front of it, as one
// script (see the head of pilot-common.js).
function scriptText(source) {
  if (source === 'pilot-common.js') return readFileSync(join(verifyDirectory, 'charts/server-common.js'), 'utf8') + '\n' + readFileSync(join(here, 'charts', source), 'utf8');
  const pilot = join(here, 'charts', source);
  return readFileSync(existsSync(pilot) ? pilot : join(verifyDirectory, 'charts', source), 'utf8');
}

function withTimeout(promise, ms, what) {
  let timer;
  return Promise.race([promise, new Promise((_, reject) => { timer = setTimeout(() => reject(Error(what + ' timed out')), ms); })]).finally(() => clearTimeout(timer));
}

// The I/O processors, each message checked against verify/contracts/processors.xml.
function processors({contracts, implementations, violations, hostRef}) {
  const result = {};
  for (const {name, uri} of contracts.processors) {
    const implementation = implementations[name];
    result[uri] = {
      async receive(send) {
        const event = send.event;
        const data = send.data === undefined ? {} : JSON.parse(JSON.stringify(send.data));
        const request = messageSchema(contracts, uri, event, ['request']);
        const problems = request ? validate(request.schema, {type: uri, event, data}) : [`no request ${event} in the contract of ${uri}`];
        if (problems.length || !implementation) {
          violations.push({processor: uri, event, direction: 'request', problems: problems.length ? problems : ['no implementation of ' + name + ' in a pilot run']});
          send.fail();
          return;
        }
        let reply;
        try { reply = await implementation.perform(event, data, {deliver() {}}); } catch (error) {
          violations.push({processor: uri, event, direction: 'perform', problems: [String(error.stack || error)]});
          try { send.fail(); } catch { /* closed */ }
          return;
        }
        const [replyEvent, replyData] = reply;
        const schema = messageSchema(contracts, uri, replyEvent, ['reply']);
        const errors = schema ? validate(schema.schema, {type: uri, event: replyEvent, data: replyData}) : [`no reply ${replyEvent} in the contract of ${uri}`];
        if (errors.length) {
          violations.push({processor: uri, event: replyEvent, direction: 'reply', problems: errors});
          try { send.fail(); } catch { /* closed */ }
          return;
        }
        try { send.answer(replyEvent, replyData); } catch { /* closed */ }
      },
    };
  }
  return result;
}

// verify/contracts/processors.xml and the pilot's own contracts
// (verify/pilot/contracts/*.xml, in the same format), as one.
function pilotContracts() {
  const contracts = loadContracts();
  for (const name of ['manual-sign-in.xml']) {
    const extra = JSON.parse(execFileSync(sxmlPath(), ['xquery', '--context-item=' + join(here, 'contracts', name), '--method=json', join(verifyDirectory, 'contracts/processors-json.xq')], {encoding: 'utf8'}));
    contracts.processors.push(...extra.processors.filter(processor => !contracts.processors.some(known => known.uri === processor.uri)));
    contracts.messages.push(...extra.messages.filter(message => !contracts.messages.some(known => known.id === message.id)));
  }
  return contracts;
}

function combine(entries) {
  const statuses = entries.map(entry => entry.status);
  return STATUS_ORDER.find(status => statuses.includes(status));
}

export async function pilot(descriptor, options = {}) {
  const target = readTarget(descriptor);
  const settings = PILOTS[target.name];
  if (!settings) throw Error('no pilot settings for ' + target.name + ' (verify/pilot/run.mjs, PILOTS)');
  const recording = join(here, 'log', target.name + '.recording.json');
  // --replay: judge again from the last live run's replies, sending nothing.
  const network = options.replay
    ? new ReplayNetwork(JSON.parse(readFileSync(recording, 'utf8')))
    : new PoliteNetwork({budgets: settings.budgets, log: join(here, 'log', target.name + '.jsonl'), timeoutMs: 20000});
  const started = new Date();
  // The path first: is what the tls probe would see the target's?
  const paths = [];
  for (const host of settings.paths) paths.push(await network.path(host));
  const intercepted = paths.some(path => path.intercepted);
  const plan = [...(intercepted ? [] : ['server-transport']), ...settings.plan, ...(intercepted ? ['pilot-path'] : [])];
  const context = {paths};
  if (settings.previous) {
    const previous = join(project, 'build/verify', settings.previous + '.json');
    if (existsSync(previous)) Object.assign(context, JSON.parse(readFileSync(previous, 'utf8')).context);
  }
  const files = [...new Set(plan.map(chartFile))];
  const linked = Object.fromEntries(files.map(file => { const chart = chartClaims(file); return [chart.name, chart]; }));
  const contracts = pilotContracts();
  const violations = [];
  const hostRef = {};
  const implementations = {http: httpProbe(network), tls: tlsProbe(network), crypto: cryptoProbe(), clock: clockProbe()};
  const compiled = compileCharts(files.map(file => ({name: file.slice(file.lastIndexOf('/') + 1), text: readFileSync(file, 'utf8')})),
    {resolver: (base, source) => scriptText(source)});
  const host = new Host(compiled, {system: 'verify-pilot', datamodel: 'native', ioProcessors: processors({contracts, implementations, violations, hostRef}), log: options.log || (() => {})});
  compiled.close();
  hostRef.host = host;
  const entries = [], observations = [];
  let merged = {...context};
  try {
    for (const name of plan) {
      if (name === 'pilot-path') merged.hsts = network.hsts || {};
      if (network.stopped) { violations.push({chart: name, direction: 'chart', problems: ['not run: ' + network.stopped]}); continue; }
      const actor = host.spawn(name, {params: {target, context: merged}});
      let done;
      try { done = await withTimeout(actor.done, CHART_TIMEOUT_MS, 'chart ' + name); } catch (error) {
        violations.push({chart: name, direction: 'chart', problems: [String(error.message || error)]});
        try { actor.terminate(); } catch { /* ended */ }
        continue;
      }
      if (done?.aborted) violations.push({chart: name, direction: 'chart', problems: ['aborted: ' + done.aborted]});
      for (const verdict of done?.verdicts || []) {
        let status = verdict.status;
        if (status === 'not-observable' && SIGN_IN_REASONS.test(verdict.observation || '')) status = 'needs-sign-in';
        for (const claim of verdict.claims) entries.push({claim, chart: name, state: verdict.state, status, debatable: !!verdict.debatable, observation: verdict.observation || ''});
        const state = linked[name]?.states.find(candidate => candidate.id === verdict.state);
        const unlinked = verdict.claims.filter(claim => !state?.claims.includes(claim));
        if (unlinked.length) violations.push({chart: name, direction: 'verdict', problems: [`state ${verdict.state} judges ${unlinked.join(' ')} without linking it`]});
      }
      for (const observation of done?.observations || []) observations.push({chart: name, ...observation});
      merged = {...merged, ...(done?.context || {})};
    }
  } finally {
    host.close();
    if (!options.replay) network.save(recording);
  }
  const claims = {};
  for (const entry of entries) (claims[entry.claim] ??= []).push(entry);
  const verdicts = Object.fromEntries(Object.entries(claims).map(([claim, list]) => [claim, combine(list)]));
  const debatable = Object.fromEntries(Object.entries(claims).map(([claim, list]) => [claim, list.some(entry => entry.debatable && entry.status === verdicts[claim])]));
  const unchecked = applicableClaims(settings.applicability).filter(claim => !(claim in verdicts));
  const report = {target, plan, paths, intercepted, verdicts, debatable, entries, observations, violations, unchecked,
    replayed: !!options.replay, network: options.replay ? JSON.parse(readFileSync(join(project, 'build/verify', target.name + '.json'), 'utf8')).network : network.summary(), userAgent: USER_AGENT, started: started.toISOString(), finished: new Date().toISOString(), context: merged};
  writeReport(report, options.out || project);
  return report;
}

function applicableClaims(applicabilities) {
  const text = readFileSync(join(project, 'claims/assessments.xml'), 'utf8');
  const wanted = new Set(applicabilities);
  const claims = [];
  for (const match of text.matchAll(/<c:assessment claim="([^"]+)"[^>]*applicability="([^"]+)"/g)) {
    if (match[2].split(' ').some(token => wanted.has(token))) claims.push(match[1]);
  }
  return claims;
}

const escape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');

function fingerprint() {
  try { return execFileSync('python3', [join(project, 'fingerprint.py')], {encoding: 'utf8'}).trim(); } catch { return 'unknown'; }
}

function counts(report) {
  const result = {};
  for (const status of Object.values(report.verdicts)) result[status] = (result[status] || 0) + 1;
  result.debatable = Object.values(report.debatable).filter(Boolean).length;
  return result;
}

export function writeReport(report, out) {
  const {target} = report;
  mkdirSync(join(out, 'evidence'), {recursive: true});
  mkdirSync(join(out, 'build/verify'), {recursive: true});
  const count = counts(report);
  const href = chart => (existsSync(join(here, 'charts', chart + '.scxml')) ? 'verify/pilot/charts/' : 'verify/charts/') + chart + '.scxml';
  const xml = ['<?xml version="1.0" encoding="utf-8"?>',
    `<t:results xmlns:t="urn:corpo:tests" kind="verifier-pilot" phase="A" target="${escape(target.name)}" roles="${escape(target.roles.join(' '))}" profile="${escape(target.profile)}" engine="tinyactors-embedded" fingerprint="${fingerprint()}" started="${report.started}" finished="${report.finished}" passed="${count.passed || 0}" failed="${count.failed || 0}" debatable="${count.debatable}" needs-sign-in="${count['needs-sign-in'] || 0}" not-claimed="${count['not-claimed'] || 0}" not-observable="${count['not-observable'] || 0}" unchecked="${report.unchecked.length}" violations="${report.violations.length}" requests="${report.network.exchanges}" replayed="${report.replayed}" user-agent="${escape(report.userAgent)}">`];
  for (const path of report.paths) xml.push(`  <t:path host="${escape(path.host)}" intercepted="${path.intercepted}" public-root="${path.publicRoot}">${escape((path.chain || []).map(c => c.subject).join(' < '))}</t:path>`);
  for (const [host, used] of Object.entries(report.network.used)) xml.push(`  <t:requests host="${escape(host)}" sent="${used}" budget="${report.network.budgets[host]}"/>`);
  if (report.network.stopped) xml.push(`  <t:stopped>${escape(report.network.stopped)}</t:stopped>`);
  for (const [claim, status] of Object.entries(report.verdicts).sort()) {
    const list = report.entries.filter(entry => entry.claim === claim);
    xml.push(`  <t:result claim="${claim}" status="${status}"${report.debatable[claim] ? ' debatable="true"' : ''} engine="tinyactors-embedded" profile="${escape(target.profile)}" assertions="${list.length}">`);
    for (const entry of list) xml.push(`    <t:check chart="${entry.chart}" state="${entry.state}" status="${entry.status}"${entry.debatable ? ' debatable="true"' : ''} href="${href(entry.chart)}#${entry.state}">${escape(entry.observation)}</t:check>`);
    xml.push('  </t:result>');
  }
  for (const observation of report.observations) xml.push(`  <t:observation topic="${escape(observation.topic)}" status="${escape(observation.status)}" chart="${observation.chart}" state="${observation.state}" href="${href(observation.chart)}#${observation.state}">${escape(observation.text)}</t:observation>`);
  for (const claim of report.unchecked) xml.push(`  <t:unchecked claim="${claim}" />`);
  for (const violation of report.violations) xml.push(`  <t:violation processor="${escape(violation.processor || violation.chart || '')}" event="${escape(violation.event || '')}" direction="${violation.direction}">${escape(violation.problems.join('; '))}</t:violation>`);
  xml.push('</t:results>');
  writeFileSync(join(out, `evidence/verify-${target.name}.xml`), xml.join('\n') + '\n');
  writeFileSync(join(out, `build/verify/${target.name}.json`), JSON.stringify({verdicts: report.verdicts, debatable: report.debatable, observations: report.observations, network: report.network, context: {clientDocument: report.context.clientDocument}}, null, 1) + '\n');
  const order = STATUS_ORDER;
  const rows = Object.entries(report.verdicts).sort(([a], [b]) => order.indexOf(report.verdicts[a]) - order.indexOf(report.verdicts[b]) || a.localeCompare(b)).map(([claim, status]) => {
    const list = report.entries.filter(entry => entry.claim === claim);
    return `<tr class="${status}"><td><a href="../../claims/registry.xml#${claim}">${claim}</a></td><td>${status}${report.debatable[claim] ? ' <em>(debatable)</em>' : ''}</td><td>${list.map(entry => `<div><code>${entry.chart}#${entry.state}</code> ${entry.status}${entry.debatable ? ' (debatable)' : ''}: ${escape(entry.observation)}</div>`).join('')}</td></tr>`;
  }).join('\n');
  const html = `<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Pilot: ${escape(target.name)}</title>
<style>:root{--fg:#111;--bg:#fff;--line:#ddd;--bad:#b00020;--good:#1b5e20;--muted:#666}@media (prefers-color-scheme: dark){:root{--fg:#eee;--bg:#161616;--line:#333;--bad:#ff6b81;--good:#7bd88f;--muted:#aaa}}
body{font:14px/1.45 system-ui,sans-serif;margin:24px;color:var(--fg);background:var(--bg);max-width:1200px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid var(--line);padding:4px 8px;text-align:left;vertical-align:top}.failed td:nth-child(2){color:var(--bad);font-weight:600}.passed td:nth-child(2){color:var(--good)}.not-claimed td:nth-child(2),.not-observable td:nth-child(2),.needs-sign-in td:nth-child(2){color:var(--muted)}code{font-size:12px;overflow-wrap:anywhere}td{overflow-wrap:anywhere}</style></head><body>
<h1>Pilot verification of ${escape(target.name)} (phase A, no sign-in)</h1>
<p>${escape(target.description)}. Roles: ${escape(target.roles.join(', '))}. Run ${report.started} to ${report.finished}, User-Agent <code>${escape(report.userAgent)}</code>.</p>
<p><strong>${count.passed || 0}</strong> passed, <strong>${count.failed || 0}</strong> failed (${count.debatable} of all verdicts marked debatable), ${count['needs-sign-in'] || 0} need sign-in, ${count['not-observable'] || 0} not observable, ${count['not-claimed'] || 0} not claimed; ${report.unchecked.length} claims of these roles no chart checked; ${report.violations.length} contract violations.</p>
<h2>Network</h2><ul>${report.paths.map(path => `<li>${escape(path.host)}: ${path.intercepted ? '<strong>intercepted</strong> (' + escape((path.chain || []).map(c => c.subject).join(' &lt; ')) + ')' : 'public root'}</li>`).join('')}
${Object.entries(report.network.used).map(([h, n]) => `<li>${escape(h)}: ${n} requests of a budget of ${report.network.budgets[h]}</li>`).join('')}${report.network.stopped ? `<li><strong>stopped:</strong> ${escape(report.network.stopped)}</li>` : ''}</ul>
${report.violations.length ? `<h2>Contract violations</h2><ul>${report.violations.map(v => `<li>${escape(v.processor || v.chart)} ${escape(v.event || '')} (${v.direction}): ${escape(v.problems.join('; '))}</li>`).join('')}</ul>` : ''}
<h2>Verdicts</h2><table><tr><th>Claim</th><th>Verdict</th><th>Observations</th></tr>
${rows}</table>
<h2>Observations without a claim in the registry</h2><table><tr><th>Topic</th><th>Status</th><th>Observation</th></tr>
${report.observations.map(o => `<tr><td>${escape(o.topic)}<br><code>${o.chart}#${o.state}</code></td><td>${escape(o.status)}</td><td>${escape(o.text)}</td></tr>`).join('\n')}</table>
<h2>Not checked</h2><p>${report.unchecked.map(claim => `<a href="../../claims/registry.xml#${claim}">${claim}</a>`).join(' ')}</p>
</body></html>
`;
  writeFileSync(join(out, `build/verify/${target.name}.html`), html);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const descriptor = process.argv.slice(2).find(arg => !arg.startsWith('--'));
  if (!descriptor) { console.error('usage: node verify/pilot/run.mjs verify/targets/pilot-<name>.xml [--replay]'); process.exit(2); }
  const report = await pilot(descriptor, {replay: process.argv.includes('--replay')});
  const count = counts(report);
  console.log(`${report.target.name}: ${JSON.stringify(count)}, ${report.unchecked.length} unchecked, ${report.violations.length} violations, requests ${JSON.stringify(report.network.used)}${report.network.stopped ? ', STOPPED: ' + report.network.stopped : ''}`);
  for (const [claim, status] of Object.entries(report.verdicts)) if (status === 'failed') console.log('  failed' + (report.debatable[claim] ? ' (debatable)' : ''), claim, report.entries.filter(entry => entry.claim === claim && entry.status === 'failed').map(entry => entry.state + ': ' + entry.observation).join(' | '));
  for (const violation of report.violations) console.log('  violation', JSON.stringify(violation).slice(0, 400));
}
