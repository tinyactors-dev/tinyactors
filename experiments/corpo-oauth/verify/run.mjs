// The verifier's runner: node verify/run.mjs verify/targets/<target>.xml [options]
//
// Reads a target descriptor (verify/schemas/target.xsd), runs the verifier
// charts for the target's roles on @tinyactors/node with the real probes
// (verify/probes.mjs) and the target's bindings, and writes the verdict per
// claim: evidence/verify-<target>.xml in the ledger's evidence format and a
// readable summary, build/verify/<target>.html. The target is a black box:
// nothing here, in the probes or in the charts imports this project's provider.
// Claims of the target's roles that no chart checked are listed as unchecked:
// the report never claims more than it ran.
//
// Options (CLI):  --ca FILE            a trust anchor (PEM), repeatable
//                 --connect HOST:PORT=HOST:PORT   dial elsewhere, keeping the URL
//                 --out DIR            where to write (default: the project)
//                 --charts A,B         run only these charts of the plan (in its order)
//                 --replay FILE        answer every request from a recording (a
//                                      production run's build/verify/<target>.recording.json)
//
// Conduct (the descriptor's <conduct>): a production target (the default) is
// reached only through the polite network of verify/pilot/network.mjs (a
// generic User-Agent, a request a second per host, a budget per host, only the
// target's hosts, a stop at 429), its exchanges logged and recorded, and the
// path to its issuer is checked first: when the certificate the verifier sees
// does not chain to a public root (a TLS-intercepting egress proxy), or the
// path cannot be checked, server-path judges the transport claims not
// observable instead of server-transport. A test target is reached directly.
import {execFileSync} from 'node:child_process';
import {mkdirSync, readFileSync, readdirSync, writeFileSync} from 'node:fs';
import {dirname, join, resolve} from 'node:path';
import {fileURLToPath, pathToFileURL} from 'node:url';
import {compileCharts, Host} from '@tinyactors/node';
import {sxmlPath} from '../toolchain.mjs';
import {loadContracts, messageSchema, validate} from './contract.mjs';
import tls from 'node:tls';
import {Network, httpProbe, tlsProbe, cryptoProbe, clockProbe, listenerProbe} from './probes.mjs';
import {PoliteNetwork, ReplayNetwork} from './pilot/network.mjs';

const here = fileURLToPath(new URL('.', import.meta.url));
const project = resolve(here, '..');

// The charts each role runs, in order. A chart is spawned with
// {target, context} and ends with donedata {verdicts, context}; the context
// it returns (discovered metadata, registered clients, issued tokens) is
// merged into the next chart's.
export const PLANS = {
  server: [
    'server-transport', 'server-discovery', 'server-registration', 'server-authorization',
    'server-token', 'server-resource', 'server-introspection', 'server-introspection-members', 'server-refresh',
    'server-revocation', 'server-openid', 'server-openid-request',
    // Optional features: each judges not-claimed when the target does not claim it.
    'server-cimd', 'server-client-credentials', 'server-implicit', 'server-hybrid', 'server-claims', 'server-encryption',
    'server-pairwise', 'server-request-object', 'server-client-configuration',
    'server-software-statement', 'server-signed-metadata', 'server-webfinger',
    'server-jwt-authentication', 'server-dpop', 'server-revocation-jsonp', 'server-web-message',
    'server-es256', 'server-device',
  ],
  client: [],
};
const SERVER_ROLES = ['authorization-server', 'openid-provider', 'resource-server'];
const CLIENT_ROLES = ['oauth-client', 'relying-party', 'mcp-client', 'native-application'];

// Which claims (by their assessment's applicability) belong to which role, for
// the list of claims a run did not check.
export const ROLE_APPLICABILITY = {
  'authorization-server': ['authorization-server', 'authorization-server-resource-server', 'authorization-server-registration', 'authorization-server-introspection', 'transport-contract', 'issuer-and-relying-party'],
  'openid-provider': ['openid-provider', 'dynamic-openid-provider', 'issuer-and-relying-party'],
  'resource-server': ['resource-server', 'authorization-server-resource-server'],
};

const STATUS_ORDER = ['failed', 'passed', 'not-observable', 'not-claimed'];
const PROCESSOR_TIMEOUT_MS = 60000;
const CHART_TIMEOUT_MS = 180000;

function sxml(args) { return execFileSync(sxmlPath(), args, {encoding: 'utf8'}); }

export function readTarget(descriptor) {
  const file = resolve(descriptor);
  sxml(['validate', '--schema', join(here, 'schemas/target.xsd'), file]);
  const target = JSON.parse(sxml(['xquery', '--context-item=' + file, '--method=json', join(here, 'schemas/target-json.xq')]));
  target.file = file;
  return target;
}

export function chartClaims(file) {
  return JSON.parse(sxml(['xquery', '--context-item=' + file, '--method=json', join(here, 'schemas/chart-claims-json.xq')]));
}

function chartFiles(kind) {
  const directory = join(here, 'charts');
  return readdirSync(directory).filter(name => name.startsWith(kind + '-') && name.endsWith('.scxml')).map(name => join(directory, name));
}

// Claims whose assessment applies to one of the roles: what a complete
// verification of this target would judge.
export function roleClaims(roles) {
  const applicabilities = new Set(roles.flatMap(role => ROLE_APPLICABILITY[role] || []));
  const text = readFileSync(join(project, 'claims/assessments.xml'), 'utf8');
  const claims = [];
  for (const match of text.matchAll(/<c:assessment claim="([^"]+)"[^>]*applicability="([^"]+)"/g)) {
    if (match[2].split(' ').some(token => applicabilities.has(token))) claims.push(match[1]);
  }
  return claims;
}

function loadBindings(target, network, given) {
  const bindings = {};
  for (const name of ['sign-in', 'client-driver', 'provisioning']) {
    if (given[name]) { bindings[name] = given[name]; continue; }
    const module = target.bindings[name];
    if (module) bindings[name] = {module: resolve(dirname(target.file), module)};
  }
  return Promise.all(Object.entries(bindings).map(async ([name, binding]) => {
    if (!binding.module) return [name, binding];
    const exports = await import(pathToFileURL(binding.module).href);
    return [name, exports.createBinding(name, {target, network})];
  })).then(Object.fromEntries);
}

// The I/O processors the charts send to, each checked against its contract.
function processorsFor({contracts, implementations, violations, hostRef}) {
  const processors = {};
  for (const {name, uri} of contracts.processors) {
    const implementation = implementations[name];
    processors[uri] = {
      async receive(send) {
        const event = send.event;
        const data = send.data === undefined ? {} : JSON.parse(JSON.stringify(send.data));
        const request = messageSchema(contracts, uri, event, ['request']);
        const problems = request ? validate(request.schema, {type: uri, event, data}) : [`no request ${event} in the contract of ${uri}`];
        if (problems.length || !implementation) {
          violations.push({processor: uri, event, direction: 'request', problems: problems.length ? problems : ['no implementation (the target names no ' + name + ' binding)']});
          send.fail();
          return;
        }
        const session = send.session;
        const context = {
          deliver(eventName, payload) {
            const schema = messageSchema(contracts, uri, eventName, ['event']);
            const errors = schema ? validate(schema.schema, {type: uri, event: eventName, data: payload}) : ['no event ' + eventName];
            if (errors.length) { violations.push({processor: uri, event: eventName, direction: 'event', problems: errors}); return; }
            try { hostRef.host.send(session, eventName, payload); } catch { /* the chart has ended */ }
          },
        };
        let reply;
        try {
          reply = await withTimeout(Promise.resolve(implementation.perform(event, data, context)), PROCESSOR_TIMEOUT_MS, `${uri} ${event}`);
        } catch (error) {
          violations.push({processor: uri, event, direction: 'perform', problems: [String(error.stack || error)]});
          try { send.fail(); } catch { /* the host closed meanwhile */ }
          return;
        }
        const [replyEvent, replyData] = reply;
        const schema = messageSchema(contracts, uri, replyEvent, ['reply']);
        const errors = schema ? validate(schema.schema, {type: uri, event: replyEvent, data: replyData}) : [`no reply ${replyEvent} in the contract of ${uri}`];
        if (errors.length) {
          violations.push({processor: uri, event: replyEvent, direction: 'reply', problems: errors});
          try { send.fail(); } catch { /* the host closed meanwhile */ }
          return;
        }
        try { send.answer(replyEvent, replyData); } catch { /* the host closed meanwhile */ }
      },
    };
  }
  return processors;
}

function withTimeout(promise, ms, what) {
  let timer;
  return Promise.race([promise, new Promise((_, reject) => { timer = setTimeout(() => reject(Error(what + ' timed out')), ms); })]).finally(() => clearTimeout(timer));
}

// Combine the entries of one claim: one failure fails it.
export function combine(entries) {
  const statuses = entries.map(entry => entry.status);
  return STATUS_ORDER.find(status => statuses.includes(status));
}

export async function verify(descriptor, options = {}) {
  const target = typeof descriptor === 'string' ? readTarget(descriptor) : descriptor;
  const ca = [...(options.ca || []), ...target.trust.map(file => readFileSync(resolve(dirname(target.file), file), 'utf8'))];
  const contracts = loadContracts();
  const kind = target.roles.some(role => SERVER_ROLES.includes(role)) ? 'server' : 'client';
  if (kind === 'server' && target.roles.some(role => CLIENT_ROLES.includes(role))) throw Error('A target is either a server or a client');
  // Client roles: the client stream's charts and runner (verify/run-client.mjs).
  if (kind === 'client') { const {runClientVerifier, runReport} = await import('./run-client.mjs'); return runReport(target, await runClientVerifier(target, options.client || {})); }
  const conduct = {...CONDUCT_DEFAULT, ...(target.conduct || {}), ...(options.conduct || {})};
  target.conduct = conduct;
  const network = networkFor(target, conduct, {ca, connect: options.connect || {}, timeoutMs: options.timeoutMs || 15000, replay: options.replay, out: options.out || project});
  const files = chartFiles(kind);
  let plan = PLANS[kind].filter(name => files.some(file => file.endsWith('/' + name + '.scxml')))
    .filter(name => !options.charts || options.charts.includes(name));
  // A production target's path: transport is judged only when the verifier
  // sees the target's own TLS.
  const paths = [];
  if (conduct.kind === 'production' && target.issuer) {
    paths.push(await pathTo(network, target.issuer));
    if (plan.includes('server-transport') && !paths.every(path => path.observed && path.intercepted === false)) plan = plan.map(name => name === 'server-transport' ? 'server-path' : name);
  }
  const linked = Object.fromEntries(files.map(file => { const chart = chartClaims(file); return [chart.name, chart]; }));
  const bindings = await loadBindings(target, network, options.bindings || {});
  const listener = listenerProbe(options.listener || {});
  const implementations = {
    http: httpProbe(network), tls: tlsProbe(network), crypto: cryptoProbe(), clock: clockProbe(options.clock), listener,
    ...bindings,
  };
  const violations = [];
  const hostRef = {};
  const compiled = compileCharts(files.map(file => ({name: file.slice(file.lastIndexOf('/') + 1), text: readFileSync(file, 'utf8')})),
    {resolver: (base, source) => readFileSync(join(here, 'charts', source), 'utf8')});
  const host = new Host(compiled, {
    system: 'verify', datamodel: 'native',
    ioProcessors: processorsFor({contracts, implementations, violations, hostRef}),
    log: options.log || (() => {}),
  });
  compiled.close();
  hostRef.host = host;
  const entries = [];
  let context = {...(options.context || {}), ...(paths.length ? {paths} : {})};
  const started = new Date();
  try {
    for (const name of plan) {
      const actor = host.spawn(name, {params: {target, context}});
      let done;
      try {
        done = await withTimeout(actor.done, options.chartTimeoutMs || CHART_TIMEOUT_MS, 'chart ' + name);
      } catch (error) {
        violations.push({chart: name, direction: 'chart', problems: [String(error.message || error)]});
        try { actor.terminate(); } catch { /* already ended */ }
        continue;
      }
      if (done?.aborted) violations.push({chart: name, direction: 'chart', problems: ['aborted: ' + done.aborted]});
      for (const verdict of done?.verdicts || []) {
        for (const claim of verdict.claims) entries.push({claim, chart: name, state: verdict.state, status: verdict.status, observation: verdict.observation || ''});
        const state = linked[name]?.states.find(candidate => candidate.id === verdict.state);
        const unlinked = verdict.claims.filter(claim => !state?.claims.includes(claim));
        if (unlinked.length) violations.push({chart: name, direction: 'verdict', problems: [`state ${verdict.state} judges ${unlinked.join(' ')} without linking it`]});
      }
      context = {...context, ...(done?.context || {})};
    }
  } finally {
    host.close();
    listener.close();
    for (const binding of Object.values(bindings)) await binding.close?.();
  }
  const claims = {};
  for (const entry of entries) (claims[entry.claim] ??= []).push(entry);
  const verdicts = Object.fromEntries(Object.entries(claims).map(([claim, list]) => [claim, combine(list)]));
  const unchecked = roleClaims(target.roles).filter(claim => !(claim in verdicts));
  const report = {target, kind, plan, verdicts, entries, violations, unchecked, started: started.toISOString(), finished: new Date().toISOString(),
    ...(network.summary ? {network: network.summary(), paths} : {})};
  if (network.save && options.write !== false) {
    mkdirSync(join(options.out || project, 'build/verify'), {recursive: true});
    network.save(join(options.out || project, `build/verify/${target.name}.recording.json`));
  }
  if (network.stopped) violations.push({chart: 'network', direction: 'conduct', problems: ['the run stopped: ' + network.stopped]});
  if (options.write !== false) writeReport(report, options.out || project);
  return report;
}

// A descriptor with no <conduct> is someone else's service.
const CONDUCT_DEFAULT = {kind: 'production', ssrfProbes: false, budget: 200, intervalMs: 1000, hosts: {}};

// The network a run uses: direct for a test target; for a production target
// the polite network, allowed the target's own hosts (its issuer, resources and
// addresses) and those its conduct lists; a recording when replaying.
function networkFor(target, conduct, {ca, connect, timeoutMs, replay, out}) {
  if (replay) return new ReplayNetwork(JSON.parse(readFileSync(replay, 'utf8')));
  if (conduct.kind !== 'production') return new Network({ca, connect, timeoutMs});
  const budgets = {};
  for (const address of [target.issuer, ...target.resources, ...Object.values(target.addresses || {})]) {
    try { budgets[new URL(address).hostname] = conduct.budget; } catch { /* not a URL */ }
  }
  for (const [host, budget] of Object.entries(conduct.hosts || {})) budgets[host] = budget || conduct.budget;
  return new PoliteNetwork({budgets, ca, connect, timeoutMs, intervalMs: conduct.intervalMs, log: join(out, `build/verify/${target.name}.network.jsonl`)});
}

// Does the certificate the verifier is shown for this address chain to one of
// Node's built-in roots? One handshake trusting only those, dialled as every
// other request is (the connect map), through the polite network's queue and
// budget. {observed, intercepted, publicRoot, chain} or {observed: false, reason}.
async function pathTo(network, address) {
  const url = new URL(address);
  const host = url.hostname, port = Number(url.port || 443);
  if (network instanceof ReplayNetwork) return network.path(host);
  const work = () => new Promise(done => {
    const dialled = network.dial(host, port);
    const socket = tls.connect({host: dialled.host, port: dialled.port, servername: host, ca: tls.rootCertificates, rejectUnauthorized: false});
    const timer = setTimeout(() => { socket.destroy(); done({host, observed: false, reason: 'timed out'}); }, network.timeoutMs);
    socket.once('secureConnect', () => {
      clearTimeout(timer);
      const chain = [];
      for (let at = socket.getPeerCertificate(true), seen = new Set(); at && at.subject && !seen.has(at.fingerprint256); at = at.issuerCertificate) {
        seen.add(at.fingerprint256);
        chain.push({subject: at.subject.CN || at.subject.O || '', issuer: at.issuer?.CN || at.issuer?.O || ''});
      }
      done({host, observed: true, intercepted: !socket.authorized, publicRoot: socket.authorized, ...(socket.authorized ? {} : {authorizationError: String(socket.authorizationError)}), chain});
      socket.destroy();
    });
    socket.once('error', error => { clearTimeout(timer); done({host, observed: false, reason: String(error.code || error.message)}); });
  });
  if (!(network instanceof PoliteNetwork)) return work();
  return network.schedule(host, async () => {
    const refused = network.admit(host);
    if (refused) return {host, observed: false, reason: refused[1]};
    const path = await work();
    network.record({method: 'HANDSHAKE', url: `tls://${host}:${port}`, purpose: 'path', publicRoot: path.publicRoot});
    network.recording.push({kind: 'path', host, reply: path});
    return path;
  });
}

const escape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');

function fingerprint() {
  try { return execFileSync('python3', [join(project, 'fingerprint.py')], {encoding: 'utf8'}).trim(); } catch { return 'unknown'; }
}

export function writeReport(report, out) {
  const {target} = report;
  mkdirSync(join(out, 'evidence'), {recursive: true});
  mkdirSync(join(out, 'build/verify'), {recursive: true});
  const counts = {};
  for (const status of Object.values(report.verdicts)) counts[status] = (counts[status] || 0) + 1;
  const xml = ['<?xml version="1.0" encoding="utf-8"?>',
    `<t:results xmlns:t="urn:corpo:tests" kind="verifier" target="${escape(target.name)}" roles="${escape(target.roles.join(' '))}" profile="${escape(target.profile)}" engine="tinyactors-embedded" fingerprint="${fingerprint()}" started="${report.started}" finished="${report.finished}" passed="${counts.passed || 0}" failed="${counts.failed || 0}" not-claimed="${counts['not-claimed'] || 0}" not-observable="${counts['not-observable'] || 0}" unchecked="${report.unchecked.length}" violations="${report.violations.length}">`];
  for (const [claim, status] of Object.entries(report.verdicts).sort()) {
    const list = report.entries.filter(entry => entry.claim === claim);
    xml.push(`  <t:result claim="${claim}" status="${status}" engine="tinyactors-embedded" profile="${escape(target.profile)}" assertions="${list.length}">`);
    for (const entry of list) xml.push(`    <t:check chart="${entry.chart}" state="${entry.state}" status="${entry.status}" href="verify/charts/${entry.chart}.scxml#${entry.state}">${escape(entry.observation)}</t:check>`);
    xml.push('  </t:result>');
  }
  for (const claim of report.unchecked) xml.push(`  <t:unchecked claim="${claim}" />`);
  for (const violation of report.violations) xml.push(`  <t:violation processor="${escape(violation.processor || violation.chart || '')}" event="${escape(violation.event || '')}" direction="${violation.direction}">${escape(violation.problems.join('; '))}</t:violation>`);
  // A production run's conduct: what it sent to each host, and why it stopped.
  for (const [host, sent] of Object.entries(report.network?.used || {})) xml.push(`  <t:requests host="${escape(host)}" sent="${sent}" budget="${report.network.budgets[host]}" />`);
  if (report.network?.stopped) xml.push(`  <t:stopped>${escape(report.network.stopped)}</t:stopped>`);
  for (const path of report.paths || []) xml.push(`  <t:path host="${escape(path.host)}" observed="${path.observed}"${path.observed ? ` intercepted="${path.intercepted}"` : ''}>${escape(path.observed ? (path.chain || []).map(link => link.subject).join(' < ') : path.reason)}</t:path>`);
  xml.push('</t:results>');
  writeFileSync(join(out, `evidence/verify-${target.name}.xml`), xml.join('\n') + '\n');
  const rows = Object.entries(report.verdicts).sort(([a], [b]) => STATUS_ORDER.indexOf(report.verdicts[a]) - STATUS_ORDER.indexOf(report.verdicts[b]) || a.localeCompare(b)).map(([claim, status]) => {
    const list = report.entries.filter(entry => entry.claim === claim);
    return `<tr class="${status}"><td><a href="../../claims/registry.xml#${claim}">${claim}</a></td><td>${status}</td><td>${list.map(entry => `<div><code>${entry.chart}#${entry.state}</code> ${entry.status}: ${escape(entry.observation)}</div>`).join('')}</td></tr>`;
  }).join('\n');
  const html = `<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Verification of ${escape(target.name)}</title>
<style>body{font:14px/1.4 system-ui,sans-serif;margin:24px;color:#111;background:#fff}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ddd;padding:4px 8px;text-align:left;vertical-align:top}.failed td:nth-child(2){color:#b00020;font-weight:600}.passed td:nth-child(2){color:#1b5e20}.not-claimed td:nth-child(2),.not-observable td:nth-child(2){color:#666}code{font-size:12px}</style></head><body>
<h1>Verification of ${escape(target.name)}</h1>
<p>${escape(target.description)}. Roles: ${escape(target.roles.join(', '))}. Issuer: ${escape(target.issuer)}. Run ${report.started} to ${report.finished}.</p>
<p><strong>${counts.passed || 0}</strong> passed, <strong>${counts.failed || 0}</strong> failed, ${counts['not-claimed'] || 0} not claimed, ${counts['not-observable'] || 0} not observable; ${report.unchecked.length} claims of these roles no verifier chart checked; ${report.violations.length} contract violations.</p>
${report.network ? `<h2>Conduct</h2><ul>${Object.entries(report.network.used).map(([host, sent]) => `<li>${escape(host)}: ${sent} requests of a budget of ${report.network.budgets[host]}</li>`).join('')}${report.network.stopped ? `<li><strong>stopped:</strong> ${escape(report.network.stopped)}</li>` : ''}${(report.paths || []).map(path => `<li>path to ${escape(path.host)}: ${path.observed ? (path.intercepted ? 'intercepted (no public root): transport not judged' : 'a public root') : 'not checked (' + escape(path.reason) + '): transport not judged'}</li>`).join('')}</ul>` : ''}
${report.violations.length ? `<h2>Contract violations</h2><ul>${report.violations.map(v => `<li>${escape(v.processor || v.chart)} ${escape(v.event || '')} (${v.direction}): ${escape(v.problems.join('; '))}</li>`).join('')}</ul>` : ''}
<h2>Verdicts</h2><table><tr><th>Claim</th><th>Verdict</th><th>Observations</th></tr>
${rows}</table>
<h2>Not checked</h2><p>${report.unchecked.map(claim => `<a href="../../claims/registry.xml#${claim}">${claim}</a>`).join(' ')}</p>
</body></html>
`;
  writeFileSync(join(out, `build/verify/${target.name}.html`), html);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const args = process.argv.slice(2);
  const options = {ca: [], connect: {}};
  let descriptor;
  for (let index = 0; index < args.length; index++) {
    const arg = args[index];
    if (arg === '--ca') options.ca.push(readFileSync(args[++index], 'utf8'));
    else if (arg === '--connect') { const [from, to] = args[++index].split('='); options.connect[from] = to; }
    else if (arg === '--out') options.out = args[++index];
    else if (arg === '--charts') options.charts = args[++index].split(',');
    else if (arg === '--replay') options.replay = args[++index];
    else descriptor = arg;
  }
  if (!descriptor) { console.error('usage: node verify/run.mjs verify/targets/<target>.xml [--ca FILE] [--connect HOST:PORT=HOST:PORT] [--out DIR]'); process.exit(2); }
  const report = await verify(descriptor, options);
  const counts = {};
  for (const status of Object.values(report.verdicts)) counts[status] = (counts[status] || 0) + 1;
  console.log(`${report.target.name}: ${JSON.stringify(counts)}, ${report.unchecked.length} unchecked, ${report.violations.length} violations`);
  for (const [claim, status] of Object.entries(report.verdicts)) if (status === 'failed') console.log('  failed', claim, report.entries.filter(entry => entry.claim === claim && entry.status === 'failed').map(entry => entry.state + ': ' + entry.observation).join(' | '));
  process.exitCode = Object.values(report.verdicts).includes('failed') || report.violations.length ? 1 : 0;
}
