// Phase B of the third-party pilot (verify/pilot/PHASES.md): the server charts
// run against a target where a person signs in, from the public verifier host
// (docs/PLAN.md, decision 13).
//
//   node site/public/signed-in.mjs site/public/targets/pilot-amp-signed-in.xml
//   node site/public/signed-in.mjs site/public/targets/pilot-standin-signed-in.xml --person-bot
//
// The verifier's client is a public client known by its Client ID Metadata
// Document on this host (site/public/clients/<name>.json, served by
// site/public/front.mjs), with its redirect URI on this host too. The sign-in
// binding (site/public/callback-sign-in.mjs) shows the person each
// authorization request on an operator page and takes the target's redirect
// back at the redirect URI; the charts are verify/charts' own, unchanged:
//
//   server-discovery      the metadata (no sign-in)
//   pilot-no-challenge    one request without code_challenge (site/public/charts): refused? redeemable?
//   server-token          codes redeemed with a wrong verifier, none, the right one, twice
//   server-resource       the MCP endpoint with the token: header, query, a tampered token
//   server-refresh        refresh, and rotation (the old refresh token refused after)
//   server-revocation     revocation, then the refresh token refused
//
// and at the end every token the run saw is revoked. --person-bot stands in
// for the person at a target with fixture sign-in (this host's own provider):
// it signs in as the test user Alice and approves, through the public origin,
// so the whole path (the target, the public callback, the operator page's
// hand-off) runs end to end without a person.
//
// What it keeps: tokens and codes in memory only, never logged and never
// written (no recording of replies: they hold tokens; the request log has
// URLs with code and token values cut). Polite network as phase A: one
// request a second per host, a budget per host (the descriptor's conduct, or
// BUDGETS below), a stop on 429, 503 with Retry-After, or a page asking
// automated clients to stop. The person's time does not count against the
// charts' deadlines: the host's clock (a SimulatedClock) stands still while a
// sign-in waits for the person.
//
// Outputs: evidence/verify-<name>.xml (the pilot's format, phase="B"),
// build/verify/<name>.html, verify/pilot/log/<name>.jsonl.
import {existsSync, readFileSync, writeFileSync} from 'node:fs';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {compileCharts, Host, SimulatedClock} from '@tinyactors/node';
import {readTarget, chartClaims} from '../../verify/run.mjs';
import {loadContracts, messageSchema, validate} from '../../verify/contract.mjs';
import {httpProbe, tlsProbe, cryptoProbe, clockProbe} from '../../verify/probes.mjs';
import {PoliteNetwork} from '../../verify/pilot/network.mjs';
import {writeReport} from '../../verify/pilot/run.mjs';
import {provisioningBinding, firstForm} from '../../verify/bindings/server-corpo.mjs';
import {callbackSignIn} from './callback-sign-in.mjs';
import {connectMap, publicFetcher} from './public-fetch.mjs';

const here = fileURLToPath(new URL('.', import.meta.url));
const project = resolve(here, '../..');
const ORIGIN = process.env.PUBLIC_ORIGIN || 'https://ta-oauth-public.exe.xyz';
export const USER_AGENT = 'oauth-conformance-verifier-pilot/0.1 (protocol conformance check; a test user signed in by a person)';

export const PLAN = ['server-discovery', 'pilot-no-challenge', 'server-token', 'server-resource', 'server-refresh', 'server-revocation'];
// Budgets when the descriptor's conduct names none: about 40 requests the
// plan makes, room for the cleanup and for one repeated run.
const BUDGETS = {'pilot-amp-signed-in': {'auth.ampcode.com': 70, 'ampcode.com': 25}};
const STATUS_ORDER = ['failed', 'passed', 'needs-sign-in', 'not-observable', 'not-claimed'];
const PROCESSOR_TIMEOUT_MS = 90000;
const CHART_TIMEOUT_MS = 30 * 60 * 1000;

// PoliteNetwork with this phase's User-Agent (the person's sign-in happens in
// their browser; the verifier's own requests carry no credentials of theirs).
class SignedInNetwork extends PoliteNetwork {
  async request(spec) {
    let host;
    try { host = new URL(spec.url).hostname; } catch { return super.request(spec); }
    const headers = {...(spec.headers || {}), 'user-agent': USER_AGENT};
    return this.schedule(host, async () => {
      const refused = this.admit(host);
      if (refused) return this.refuse(spec, ...refused);
      const reply = await Object.getPrototypeOf(PoliteNetwork.prototype).request.call(this, {...spec, headers});
      const [kind, data] = reply;
      this.record({method: spec.method, url: redact(spec.url), status: kind === 'http.response' ? data.status : undefined, failed: kind === 'http.failed' ? data.code : undefined, elapsedMs: data.elapsedMs});
      if (kind === 'http.response') {
        const retry = data.headers['retry-after'];
        if (data.status === 429 || (data.status === 503 && retry) || (data.status >= 400 && /\b(automated (clients?|requests?|traffic)|bot traffic|too many requests|rate limit(ed)?|please (stop|slow down))\b/i.test(String(data.body || '').slice(0, 4000)))) {
          this.stopped = `${host} answered ${data.status}${retry ? ' (Retry-After ' + retry + ')' : ''} to ${spec.method} ${redact(spec.url)}`;
        }
      }
      return reply;
    });
  }
}
function redact(url) {
  try {
    const parsed = new URL(url);
    for (const name of ['code', 'token', 'code_verifier', 'subject_token', 'device_code', 'refresh_token', 'access_token']) if (parsed.searchParams.has(name)) parsed.searchParams.set(name, '...');
    return parsed.href;
  } catch { return url; }
}

function chartFile(name) {
  for (const directory of [join(here, 'charts'), join(project, 'verify/pilot/charts'), join(project, 'verify/charts')]) {
    const file = join(directory, name + '.scxml');
    if (existsSync(file)) return file;
  }
  throw Error('no chart ' + name);
}
function scriptText(source) {
  if (source === 'pilot-common.js') return readFileSync(join(project, 'verify/charts/server-common.js'), 'utf8') + '\n' + readFileSync(join(project, 'verify/pilot/charts/pilot-common.js'), 'utf8');
  return readFileSync(join(project, 'verify/charts', source), 'utf8');
}

// The I/O processors, each message checked against verify/contracts/processors.xsd.
function processors({contracts, implementations, violations, hostRef, tap = () => {}}) {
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
          violations.push({processor: uri, event, direction: 'request', problems: problems.length ? problems : ['no implementation of ' + name + ' in a signed-in pilot run']});
          send.fail();
          return;
        }
        const session = send.session;
        const context = {deliver(eventName, payload) { try { hostRef.host.send(session, eventName, payload); } catch { /* ended */ } }};
        let reply;
        try {
          const work = Promise.resolve(implementation.perform(event, data, context));
          // A sign-in waits for a person: no timeout but the binding's own.
          reply = name === 'sign-in' ? await work : await withTimeout(work, PROCESSOR_TIMEOUT_MS, `${uri} ${event}`);
        } catch (error) {
          violations.push({processor: uri, event, direction: 'perform', problems: [String(error.message || error)]});
          try { send.fail(); } catch { /* closed */ }
          return;
        }
        const [replyEvent, replyData] = reply;
        if (name === 'http' && replyEvent === 'http.response') tap(replyData);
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

function withTimeout(promise, ms, what) {
  let timer;
  return Promise.race([promise, new Promise((_, reject) => { timer = setTimeout(() => reject(Error(what + ' timed out')), ms); })]).finally(() => clearTimeout(timer));
}

// Every token anywhere in the charts' contexts, for the cleanup: the values
// of access_token and refresh_token members, and the revoke lists.
export function tokensIn(value, found = new Map()) {
  if (Array.isArray(value)) { for (const item of value) tokensIn(item, found); return found; }
  if (!value || typeof value !== 'object') return found;
  if (typeof value.token === 'string' && (value.hint === 'access_token' || value.hint === 'refresh_token')) found.set(value.token, value.hint);
  for (const [key, item] of Object.entries(value)) {
    if ((key === 'access_token' || key === 'refresh_token') && typeof item === 'string' && item) found.set(item, key);
    else if (item && typeof item === 'object') tokensIn(item, found);
  }
  return found;
}

// The stand-in's person: the fixture sign-in as Alice, consent approved (or
// denied when the chart asks), through the public origin like a browser.
export function personBot({signIn, origin = ORIGIN, log = () => {}}) {
  let busy = false;
  const fetch = publicFetcher(origin);
  const handled = new Set();
  // A person reports an error page once, through the operator page's form.
  const giveUp = async (entry, text) => {
    log('person-bot: sign-in ' + entry.id + ' stopped: ' + text);
    try {
      const response = await fetch(signIn.operatorURL + '/failed', {method: 'POST', redirect: 'manual', headers: {'content-type': 'application/x-www-form-urlencoded'}, body: new URLSearchParams({id: String(entry.id), text}).toString()});
      if (response.status === 303) return;
    } catch { /* the form is out of reach: tell the binding directly */ }
    signIn.report(entry.id, text);
  };
  const act = async () => {
    if (busy) return;
    const entry = signIn.pending().find(candidate => !handled.has(candidate.id));
    if (!entry) return;
    handled.add(entry.id);
    busy = true;
    try {
      const cookies = new Map();
      const send = async (url, init = {}) => {
        const cookie = [...cookies].map(([k, v]) => k + '=' + v).join('; ');
        const response = await fetch(url, {redirect: 'manual', ...init, headers: {...(init.headers || {}), ...(cookie ? {cookie} : {}), accept: 'text/html'}});
        for (const line of response.headers.getSetCookie()) { const [pair] = line.split(';'); const at = pair.indexOf('='); cookies.set(pair.slice(0, at).trim(), pair.slice(at + 1).trim()); }
        return response;
      };
      let url = entry.url, init = {};
      for (let step = 0; step < 15; step++) {
        if (url.startsWith(signIn.callbackURL)) { await send(url); log('person-bot: delivered the response of sign-in ' + entry.id); return; }
        // Sent to another site (a redirect URI that is not this host's): a person
        // copies the address bar into the operator page.
        if (new URL(url).host !== new URL(entry.url).host) {
          const response = await fetch(signIn.operatorURL + '/returned', {method: 'POST', redirect: 'manual', headers: {'content-type': 'application/x-www-form-urlencoded'}, body: new URLSearchParams({id: String(entry.id), url}).toString()}).catch(() => null);
          if (response?.status !== 303) signIn.returned(entry.id, url);
          log('person-bot: pasted the address sign-in ' + entry.id + ' ended on (another site)');
          return;
        }
        const response = await send(url, init);
        init = {};
        const location = response.headers.get('location');
        if (response.status >= 300 && response.status < 400 && location) { url = new URL(location, url).href; continue; }
        const html = await response.text();
        const form = response.status === 200 ? firstForm(html) : null;
        if (form && /name="user"/.test(html)) { url = new URL(form.action, url).href; init = {method: 'POST', headers: {'content-type': 'application/x-www-form-urlencoded'}, body: new URLSearchParams({...form.fields, user: 'alice'}).toString()}; continue; }
        if (form && form.fields.flow !== undefined && form.fields.csrf !== undefined) { url = new URL(form.action || '/consent', url).href; init = {method: 'POST', headers: {'content-type': 'application/x-www-form-urlencoded'}, body: new URLSearchParams({flow: form.fields.flow, csrf: form.fields.csrf, approve: entry.consent === 'deny' ? 'no' : 'yes'}).toString()}; continue; }
        // An error page: the person reports it, as a person would.
        return await giveUp(entry, 'HTTP ' + response.status + ' at ' + url.split('?')[0]);
      }
      return await giveUp(entry, 'too many steps');
    } catch (error) {
      await giveUp(entry, 'the browser could not load a page: ' + String(error.cause?.code || error.message || error));
    } finally { busy = false; setTimeout(act, 200); }
  };
  signIn.onChange(() => setTimeout(act, 300));
  return {act};
}

async function revokeAll({network, metadata, client, tokens}) {
  const results = [];
  if (!metadata?.revocation_endpoint || !client) return {revoked: 0, results: ['no revocation endpoint or client: ' + tokens.size + ' tokens not revoked (they expire on their own)']};
  // Refresh tokens first: revoking one may revoke its access tokens too (RFC 7009 2.1).
  const ordered = [...tokens].sort(([, a], [, b]) => (a === 'refresh_token' ? 0 : 1) - (b === 'refresh_token' ? 0 : 1));
  for (const [token, hint] of ordered) {
    const form = new URLSearchParams({token, token_type_hint: hint, client_id: client.client_id}).toString();
    const [kind, data] = await network.request({label: 'cleanup', url: metadata.revocation_endpoint, method: 'POST', headers: {'content-type': 'application/x-www-form-urlencoded', accept: 'application/json'}, body: form});
    results.push(hint + ': ' + (kind === 'http.response' ? 'HTTP ' + data.status : data.code || data.error));
  }
  return {revoked: results.filter(result => /HTTP 200/.test(result)).length, results};
}

export async function signedIn(descriptor, {personBotEnabled = false, log = console.log, port = 18500} = {}) {
  const target = readTarget(descriptor);
  const client = target.clients.find(candidate => candidate.purpose === 'cimd-own');
  if (!client) throw Error(target.name + ' names no client of purpose cimd-own (the verifier\'s own metadata document on this host)');
  const clientName = /\/pilot\/([a-z0-9-]+)\/client\.json$/.exec(client.client_id)?.[1];
  if (!clientName || !client.client_id.startsWith(ORIGIN + '/')) throw Error('the cimd-own client must be a document of this host: ' + ORIGIN + '/pilot/<name>/client.json');
  const budgets = Object.keys(target.conduct?.hosts || {}).length ? target.conduct.hosts : BUDGETS[target.name];
  if (!budgets) throw Error('no request budgets for ' + target.name + ' (the descriptor\'s conduct hosts, or BUDGETS in site/public/signed-in.mjs)');
  // This host's own URLs are dialed at their public address (site/public/public-fetch.mjs).
  const network = new SignedInNetwork({budgets, log: join(project, 'verify/pilot/log', target.name + '.jsonl'), timeoutMs: 20000, connect: await connectMap(ORIGIN)});
  const signIn = callbackSignIn({origin: ORIGIN, client: clientName, port, title: 'Verifier sign-in: ' + target.name, target: target.description});
  await signIn.start();
  log('OPERATOR PAGE (open it in the browser you sign in with; keep it open): ' + signIn.operatorURL);
  if (personBotEnabled) personBot({signIn, log});
  const started = new Date();
  const paths = [];
  for (const host of [...new Set([target.issuer, ...target.resources].map(url => new URL(url).hostname))]) if (host in budgets) paths.push(await network.path(host));
  const files = [...new Set([...PLAN, 'server-grant'].map(chartFile))];
  const linked = Object.fromEntries(files.map(file => { const chart = chartClaims(file); return [chart.name, chart]; }));
  const contracts = loadContracts();
  const violations = [], entries = [], observations = [];
  const hostRef = {};
  const implementations = {http: httpProbe(network), tls: tlsProbe(network), crypto: cryptoProbe(), clock: clockProbe(), 'sign-in': signIn.binding, provisioning: provisioningBinding({})};
  const compiled = compileCharts(files.map(file => ({name: file.slice(file.lastIndexOf('/') + 1), text: readFileSync(file, 'utf8')})), {resolver: (base, source) => scriptText(source)});
  const clock = new SimulatedClock();
  // Every token a response of the target carried, whichever chart asked and
  // whether or not the chart hands it on: the cleanup revokes them all.
  const issued = new Map();
  const tap = response => {
    let body = null;
    try { body = JSON.parse(response.body); } catch { return; }
    tokensIn(body, issued);
  };
  const host = new Host(compiled, {system: 'verify-pilot-signed-in', datamodel: 'native', clock, ioProcessors: processors({contracts, implementations, violations, hostRef, tap}), log: () => {}});
  compiled.close();
  hostRef.host = host;
  // The host's clock follows the wall clock, except while a person signs in.
  let last = Date.now();
  const pump = setInterval(() => { const now = Date.now(); if (signIn.waiting() === 0) clock.increment(now - last); last = now; }, 50);
  let merged = {clients: {public: {client_id: client.client_id, token_endpoint_auth_method: 'none', redirect_uri: client.redirect_uri}}};
  let cleanup = null, interrupted = null;
  // Stopped from outside (pilot.sh stop): the waiting sign-in fails, no later
  // chart starts, and the cleanup still revokes every token.
  const interrupt = () => { interrupted = 'stopped by the operator'; signIn.finish('stopping'); };
  process.once('SIGINT', interrupt);
  process.once('SIGTERM', interrupt);
  try {
    for (const name of PLAN) {
      if (interrupted) { violations.push({chart: name, direction: 'chart', problems: ['not run: ' + interrupted]}); continue; }
      if (network.stopped) { violations.push({chart: name, direction: 'chart', problems: ['not run: ' + network.stopped]}); continue; }
      log('chart ' + name);
      const actor = host.spawn(name, {params: {target, context: merged}});
      let done;
      try { done = await withTimeout(actor.done, CHART_TIMEOUT_MS, 'chart ' + name); } catch (error) {
        violations.push({chart: name, direction: 'chart', problems: [String(error.message || error)]});
        try { actor.terminate(); } catch { /* ended */ }
        continue;
      }
      if (done?.aborted) violations.push({chart: name, direction: 'chart', problems: ['aborted: ' + done.aborted]});
      for (const verdict of done?.verdicts || []) {
        for (const claim of verdict.claims) entries.push({claim, chart: name, state: verdict.state, status: verdict.status, debatable: !!verdict.debatable, observation: verdict.observation || ''});
        const state = linked[name]?.states.find(candidate => candidate.id === verdict.state);
        const unlinked = verdict.claims.filter(claim => !state?.claims.includes(claim));
        if (unlinked.length) violations.push({chart: name, direction: 'verdict', problems: [`state ${verdict.state} judges ${unlinked.join(' ')} without linking it`]});
      }
      for (const observation of done?.observations || []) observations.push({chart: name, ...observation});
      const tokensSoFar = tokensIn(merged);
      merged = {...merged, ...(done?.context || {}), revoke: [...(merged.revoke || []), ...[...tokensSoFar].map(([token, hint]) => ({token, hint})), ...((done?.context || {}).revoke || [])]};
      log('  ' + (done?.verdicts || []).length + ' verdicts' + (done?.aborted ? ', aborted: ' + done.aborted : ''));
    }
  } finally {
    clearInterval(pump);
    host.close();
    // Every token the run saw, revoked, whatever happened above.
    const tokens = tokensIn(merged, new Map(issued));
    issued.clear();
    cleanup = await revokeAll({network, metadata: merged.metadata, client: merged.clients?.public, tokens}).catch(error => ({revoked: 0, results: ['cleanup failed: ' + error.message]}));
    log('cleanup: revoked ' + cleanup.revoked + ' of ' + tokens.size + ' tokens (' + cleanup.results.join(', ') + ')');
    signIn.finish('done; every token the run obtained was revoked (' + cleanup.revoked + ' of ' + tokens.size + ')');
    setTimeout(() => signIn.close(), 20000).unref();
    merged = null;
  }
  const claims = {};
  for (const entry of entries) (claims[entry.claim] ??= []).push(entry);
  const verdicts = Object.fromEntries(Object.entries(claims).map(([claim, list]) => [claim, STATUS_ORDER.find(status => list.some(entry => entry.status === status))]));
  const debatable = Object.fromEntries(Object.entries(claims).map(([claim, list]) => [claim, list.some(entry => entry.debatable && entry.status === verdicts[claim])]));
  const unchecked = [...new Set(Object.values(linked).flatMap(chart => chart.states.flatMap(state => state.claims)))].filter(claim => !(claim in verdicts)).sort();
  observations.push({chart: 'signed-in', state: 'cleanup', topic: 'cleanup', status: 'note', text: 'tokens revoked at the end of the run: ' + cleanup.results.join(', ')});
  const report = {target, plan: PLAN, paths, intercepted: paths.some(path => path.intercepted), verdicts, debatable, entries, observations, violations, unchecked,
    replayed: false, network: network.summary(), userAgent: USER_AGENT, started: started.toISOString(), finished: new Date().toISOString(), context: {}};
  writeReport(report, project);
  // writeReport writes phase A's header; this is phase B.
  const evidence = join(project, `evidence/verify-${target.name}.xml`), html = join(project, `build/verify/${target.name}.html`);
  writeFileSync(evidence, readFileSync(evidence, 'utf8').replace('kind="verifier-pilot" phase="A"', 'kind="verifier-pilot" phase="B"').replaceAll('verify/charts/pilot-no-challenge.scxml', 'site/public/charts/pilot-no-challenge.scxml'));
  writeFileSync(html, readFileSync(html, 'utf8').replace('(phase A, no sign-in)', '(phase B, a person signed in)'));
  return report;
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const descriptor = process.argv.slice(2).find(arg => !arg.startsWith('--'));
  if (!descriptor) { console.error('usage: node site/public/signed-in.mjs site/public/targets/<name>.xml [--person-bot]'); process.exit(2); }
  const stamp = () => new Date().toISOString().slice(11, 19);
  const report = await signedIn(descriptor, {personBotEnabled: process.argv.includes('--person-bot'), log: line => console.log(stamp() + ' ' + line)});
  const counts = {};
  for (const status of Object.values(report.verdicts)) counts[status] = (counts[status] || 0) + 1;
  console.log(`${report.target.name}: ${JSON.stringify(counts)}, ${report.unchecked.length} unchecked, ${report.violations.length} violations, requests ${JSON.stringify(report.network.used)}${report.network.stopped ? ', STOPPED: ' + report.network.stopped : ''}`);
  for (const [claim, status] of Object.entries(report.verdicts)) if (status === 'failed') console.log('  failed', claim, report.entries.filter(entry => entry.claim === claim && entry.status === 'failed').map(entry => entry.chart + '#' + entry.state + ': ' + entry.observation).join(' | ').slice(0, 400));
  for (const violation of report.violations) console.log('  violation', JSON.stringify(violation).slice(0, 300));
  for (const observation of report.observations) console.log('  observation', observation.topic, observation.status, String(observation.text).slice(0, 300));
  console.log(`evidence/verify-${report.target.name}.xml, build/verify/${report.target.name}.html`);
  process.exit(0);
}
