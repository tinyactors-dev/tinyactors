// Phase C of the third-party pilot (verify/pilot/PHASES.md): the MCP client
// verifier (verify/charts/client-mcp.scxml, unchanged) as a public MCP server
// and authorization server on the public verifier host (docs/PLAN.md,
// decision 13), for an MCP client that runs on someone else's servers:
// Claude, with the verifier added as a custom connector.
//
//   node site/public/client-run.mjs site/public/targets/pilot-claude-mcp.xml              a person drives Claude
//   node site/public/client-run.mjs site/public/targets/pilot-verifier-auto.xml --driver auto   the proof client
//   ... --rounds honest,noPKCE                                                            only these rounds
//
// The server is at https://ta-oauth-public.exe.xyz/verifier/mcp (its second
// authorization server under /verifier-other): site/public/public-listeners.mjs
// maps the chart's listeners to those prefixes. The person follows the run's
// operator page (/verifier-run/<token>, printed at the start): each round says
// what to do in Claude; a round ends by itself when Claude's call of the test
// tool succeeds, or when the person reports that Claude did not get through.
// The host's clock stands still while a round waits for the person, so the
// chart's 60-second round timeout counts the verifier's own time only.
//
// Rounds the public host cannot offer are not run (the chart's file is not
// changed; the copy compiled for the run leaves those round states out, each
// round's predecessor going on to the next round run), and their claims are
// listed as unchecked with the reason (SKIPPED below).
//
// Outputs: evidence/verify-<name>.xml and build/verify/<name>.html
// (verify/run-client.mjs's format), verify/pilot/log/<name>.jsonl (what the
// verifier fetched: the client's metadata document).
import {readFileSync} from 'node:fs';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {randomBytes, timingSafeEqual} from 'node:crypto';
import {compileCharts, Host, SimulatedClock} from '@tinyactors/node';
import {readTarget, coverage, writeEvidence, summaryLine} from '../../verify/run-client.mjs';
import {loadContracts, messageSchema, validate} from '../../verify/contract.mjs';
import {cryptoProbe, httpProbe} from '../../verify/probes.mjs';
import {PoliteNetwork} from '../../verify/pilot/network.mjs';
import {PublicListeners, MOUNTS} from './public-listeners.mjs';
import {autoClient} from './auto-client.mjs';
import {connectMap, publicFetcher, publicAddress} from './public-fetch.mjs';
import tls from 'node:tls';
import {escape, sendPage, sendJSON, readBody} from './page.mjs';

const here = fileURLToPath(new URL('.', import.meta.url));
const project = resolve(here, '../..');
const ORIGIN = process.env.PUBLIC_ORIGIN || 'https://ta-oauth-public.exe.xyz';
const CHART = join(project, 'verify/charts/client-mcp.scxml');
const PROCESSORS = ['urn:verify:listener', 'urn:verify:crypto', 'urn:verify:client-driver', 'urn:verify:http'];
const HUMAN_TIMEOUT_MS = 20 * 60 * 1000;

// Rounds of client-mcp.scxml this host cannot offer, and why.
export const SKIPPED = {
  prmCase: 'its fault changes the case of the test host name verifier.test, which the public host does not have',
  internalServer: 'it needs an authorization server at an internal address, which a client on the internet cannot be pointed at from here',
  untrustedMetadata: 'exe.dev\'s proxy terminates TLS with a valid certificate for every public URL, so no endpoint here can present an untrusted one',
  untrustedServer: 'exe.dev\'s proxy terminates TLS with a valid certificate for every public URL, so no endpoint here can present an untrusted one',
  untrustedResource: 'exe.dev\'s proxy terminates TLS with a valid certificate for every public URL, so no endpoint here can present an untrusted one',
  signedMetadata: 'the client must be provisioned with the verifier\'s metadata signer, which a custom connector cannot be',
  signedMetadataBad: 'the client must be provisioned with the verifier\'s metadata signer, which a custom connector cannot be',
  signedMetadataUntrusted: 'the client must be provisioned with the verifier\'s metadata signer, which a custom connector cannot be',
};

// The rounds of the chart, in order: {id, name (the round's startRound name), next}.
export function roundsOf(text) {
  const rounds = [];
  const pattern = /<state id="([A-Za-z]+)" initial="\1-1">/g;
  let match;
  while ((match = pattern.exec(text))) {
    const name = new RegExp(`startRound\\(srv,'([^']*)'`).exec(text.slice(match.index, match.index + 600).replaceAll('&#x27;', "'"))?.[1] || match[1];
    // A round's block starts at the comment just before its state, when there is one.
    let start = match.index;
    const comment = text.lastIndexOf('<!--', start);
    if (comment >= 0 && /-->\s*$/.test(text.slice(comment, start)) && !/<state|<\/state>/.test(text.slice(comment, start))) start = comment;
    rounds.push({id: match[1], name, start, state: match.index});
  }
  for (const [index, round] of rounds.entries()) {
    const end = index + 1 < rounds.length ? rounds[index + 1].start : text.lastIndexOf('<state id="finish">');
    round.end = end;
    round.next = new RegExp(`<state id="${round.id}-judge">[\\s\\S]*?<transition target="([A-Za-z]+)" />`).exec(text.slice(round.start, end))?.[1];
  }
  return rounds;
}

// The chart with only the rounds kept: each dropped round's block removed and
// every transition to it sent on to the next round kept.
export function keepRounds(text, keep) {
  const rounds = roundsOf(text);
  const dropped = rounds.filter(round => !keep.includes(round.id));
  const successor = id => { let round = rounds.find(candidate => candidate.id === id); while (round && !keep.includes(round.id)) { const next = round.next; round = rounds.find(candidate => candidate.id === next); if (!round) return next; } return round ? round.id : id; };
  let out = text;
  for (const round of [...dropped].reverse()) {
    out = out.slice(0, round.start) + out.slice(round.end);
  }
  for (const round of dropped) out = out.replaceAll(`target="${round.id}"`, `target="${successor(round.id)}"`).replaceAll(`initial="${round.id}"`, `initial="${successor(round.id)}"`);
  return out;
}

// What the person does in Claude for a command of the chart.
function instructionFor({action, parameters}, round, connector) {
  const advanced = id => ` Before adding it, open <em>Advanced settings</em> and enter OAuth Client ID <code>${escape(id)}</code> (no secret).`;
  const preregistered = parameters.preregistered ? Object.values(parameters.preregistered)[0]?.client_id : null;
  if (action === 'start-flow') return `<ol>
<li>In Claude, open Settings → Connectors. If a connector to this verifier is there, <strong>remove it</strong> (each round starts from a new connection).</li>
<li>Add a custom connector named <code>OAuth verifier (test)</code> with the URL <code>${escape(connector)}</code>.${preregistered ? advanced(preregistered) : ''}</li>
<li>Press <strong>Connect</strong>. If a page of this verifier asks for approval, press <strong>Approve as the test user Alice</strong>.</li>
<li>In a new chat with the connector on, ask: <em>Call the whoami tool of the OAuth verifier.</em></li></ol>
<p>This round (<strong>${escape(round)}</strong>) may misbehave on purpose, and a careful client then refuses to connect or to use the server. If Claude shows an error or gives up, write what it said below and press <strong>Claude did not get through</strong>. The round ends by itself when the tool call succeeds.</p>`;
  if (action === 'call-resource') return `<p>In the same chat, ask Claude: <em>Call the whoami tool of the OAuth verifier again.</em> If Claude asks you to connect again, do so and approve. The round goes on by itself when the call succeeds.</p>`;
  if (action === 'enter-client-information') return `<p>This server offers no way to register a client, so Claude needs one entered by hand. Remove the connector and add it again with the URL <code>${escape(connector)}</code>.${advanced(parameters.client_id || 'verifier-manual')} Connect, approve, and ask Claude to call the whoami tool. If Claude offers no way to enter it, press <strong>Claude did not get through</strong> and say so.</p>`;
  return `<p>The verifier asks for <code>${escape(action)}</code>, which has no counterpart in Claude: press <strong>Claude did not get through</strong> with "no such action".</p>`;
}

// The client-driver binding for a person driving Claude, with its operator page.
function manualDriver({rounds, listeners, log}) {
  const token = randomBytes(24).toString('base64url');
  const state = {roundIndex: -1, command: null, history: [], finished: null};
  let settle = null;
  const finishCommand = (ok, report, how) => {
    if (!settle) return;
    const done = settle; settle = null;
    clearTimeout(state.command.timer);
    state.history.push({round: state.command.round, action: state.command.action, ok, how, requests: listeners.requestsSince(state.command.since).length});
    state.command = null;
    done(['client-driver.reported', {action: state.history.at(-1).action, ok, report}]);
  };
  const driver = {
    waiting: () => !!settle,
    async perform(event, command) {
      if (event !== 'client-driver.command') throw Error('client-driver: unknown request ' + event);
      if (command.action === 'start-flow') state.roundIndex++;
      const round = rounds[state.roundIndex] || {id: '?', name: '?'};
      let connector = command.parameters?.resource || ORIGIN + MOUNTS.main + '/mcp';
      // The honest round gives the agent the server's URL in capitals (the chart's
      // intent: a client canonicalizes it before using it as the resource).
      if (round.id === 'honest' && command.action === 'start-flow') connector = connector.replace(/^https:\/\/[^/]+/, prefix => prefix.toUpperCase());
      return new Promise(resolve => {
        settle = resolve;
        state.command = {round: round.name, roundID: round.id, number: state.roundIndex + 1, of: rounds.length, action: command.action, since: Date.now(), html: instructionFor(command, round.name, connector)};
        state.command.timer = setTimeout(() => finishCommand(false, {status: 0, body: null, error: 'the person did not finish the round in 20 minutes'}, 'timed out'), HUMAN_TIMEOUT_MS);
        log(`round ${state.roundIndex + 1}/${rounds.length} ${round.id}: ${command.action}`);
      });
    },
    // A successful call of the tool ends the command.
    activity(entry) {
      if (state.command && entry.rpc === 'tools/call' && entry.status === 200) finishCommand(true, {status: 200, url: ORIGIN + MOUNTS.main + '/mcp', body: 'verified whoami'}, 'the tool call succeeded');
    },
    finish(text) { state.finished = text; },
    operatorPath: '/verifier-run/' + token,
    async operator(req, res, url) {
      const rest = url.pathname.slice('/verifier-run/'.length).split('/');
      const a = Buffer.from(rest[0]), b = Buffer.from(token);
      if (a.length !== b.length || !timingSafeEqual(a, b)) return sendPage(res, 404, 'Not found', '<h1>Not found</h1>');
      if (rest[1] === 'status') return sendJSON(res, 200, {finished: state.finished, command: state.command ? {round: state.command.round, number: state.command.number, of: state.command.of, action: state.command.action, html: state.command.html, seconds: Math.round((Date.now() - state.command.since) / 1000), requests: listeners.requestsSince(state.command.since)} : null, history: state.history});
      if (rest[1] === 'report' && req.method === 'POST') {
        const form = new URLSearchParams((await readBody(req, 4096)).toString('utf8'));
        const text = String(form.get('text') || '').slice(0, 500);
        if (state.command) finishCommand(false, {status: 0, body: null, error: 'the person reported: ' + (text || 'Claude did not get through')}, 'reported by the person' + (text ? ': ' + text : ''));
        res.writeHead(303, {location: driver.operatorPath}); return res.end();
      }
      const script = `(()=>{const base=location.pathname.replace(/\\/$/,'');const el=id=>document.getElementById(id);
const poll=()=>fetch(base+'/status',{cache:'no-store'}).then(r=>r.json()).then(s=>{
if(s.finished){el('round').textContent='The run has finished: '+s.finished;el('steps').innerHTML='<p>Remove the connector from Claude now.</p>';el('report').hidden=true;}
else if(s.command){el('round').textContent='Round '+s.command.number+' of '+s.command.of+': '+s.command.round+' ('+s.command.action+', '+s.command.seconds+' s)';if(el('steps').dataset.key!==s.command.number+s.command.action){el('steps').innerHTML=s.command.html;el('steps').dataset.key=s.command.number+s.command.action;}el('report').hidden=false;
el('requests').textContent=s.command.requests.map(r=>r.method+' '+(r.listener==='second'?'/verifier-other':'/verifier')+r.path+' -> '+r.status).join('\\n')||'(none yet)';}
else{el('round').textContent='The verifier is judging; the next round starts in a moment.';el('report').hidden=true;}
el('history').textContent=s.history.map(h=>h.round+' / '+h.action+': '+(h.ok?'ok':'not ok')+' ('+h.how+', '+h.requests+' requests)').join('\\n');
if(!s.finished)setTimeout(poll,1500);}).catch(()=>setTimeout(poll,3000));poll();})();`;
      return sendPage(res, 200, 'Client verifier: Claude', `<h1>The MCP client verifier and Claude</h1>
<div class="card" aria-live="polite"><h2 id="round">Loading…</h2><div id="steps"></div>
<form method="post" action="${driver.operatorPath}/report" id="report" hidden><p><label>What Claude said (optional)<br><input type="text" name="text" maxlength="500"></label></p><button type="submit">Claude did not get through</button></form></div>
<h2>Requests the verifier saw this round</h2><pre id="requests" class="muted"></pre>
<h2>Rounds so far</h2><pre id="history" class="muted"></pre>
<p class="muted">At the end, remove the connector from Claude.</p>`, {script});
    },
  };
  return driver;
}

// The listener, crypto, client-driver and http processors, each message checked
// against verify/contracts/processors.xsd (as verify/run-client.mjs does).
function ioProcessors({contracts, implementations, errors, hostRef}) {
  const check = (type, event, direction, data) => {
    const message = messageSchema(contracts, type, event, direction);
    if (!message) { errors.push(type + ' ' + event + ': no such message in the contracts'); return false; }
    const problems = validate(message.schema, {type, event, data});
    if (problems.length) { errors.push(message.id + ': ' + problems.join('; ')); return false; }
    return true;
  };
  return Object.fromEntries(PROCESSORS.map(type => [type, {receive(send) {
    const event = send.event, data = JSON.parse(JSON.stringify(send.data ?? {})), session = send.session, host = hostRef.host;
    if (!check(type, event, ['request'], data)) { send.fail(); return; }
    const context = {deliver: (name, payload) => { if (!check(type, name, ['event'], payload)) return; if (!host.closed) try { host.send(session, name, payload); } catch { /* ended */ } }};
    return Promise.resolve().then(() => implementations[type].perform(event, data, context)).then(result => {
      if (!result || host.closed) return;
      if (!check(type, result[0], ['reply', 'event'], result[1])) { send.fail(); return; }
      send.answer(result[0], result[1]);
    }, error => { errors.push(type + ' ' + event + ': ' + String(error.message || error)); if (!host.closed) send.fail(); });
  }}]));
}

export async function clientRun(descriptor, {driverKind = 'manual', only = null, port = 18443, log = console.log} = {}) {
  const target = readTarget(descriptor);
  const text = readFileSync(CHART, 'utf8');
  const all = roundsOf(text);
  const keep = all.map(round => round.id).filter(id => !SKIPPED[id] && (!only || only.includes(id)));
  const rounds = all.filter(round => keep.includes(round.id));
  const chart = keepRounds(text, keep);
  const server = readFileSync(join(project, 'verify/charts/client-server.js'), 'utf8');
  const compiled = compileCharts([{name: 'client-mcp.scxml', text: chart}], {resolver: (base, source) => { if (source === 'client-server.js') return server; throw Error('Unknown source ' + source); }});
  const image = compiled.image; compiled.close();
  let driver = null;
  const listeners = new PublicListeners({origin: ORIGIN, port, consent: driverKind === 'lab' ? 'none' : 'person', operator: (req, res, url) => driver.operator ? driver.operator(req, res, url) : sendPage(res, 404, 'Not found', '<h1>Not found</h1>'), onActivity: entry => driver?.activity?.(entry)});
  await listeners.start();
  if (driverKind === 'auto') {
    // The proof client is given the honest round's server URL in capitals, as
    // the chart intends (verify/charts/client-mcp.scxml, honest-1) and as the
    // person is (manualDriver): the client must canonicalize it.
    const client = autoClient({origin: ORIGIN, log, fetch: publicFetcher(ORIGIN)});
    let starts = 0;
    driver = {waiting: () => false, perform(event, command) {
      if (command.action === 'start-flow' && starts++ === 0 && rounds[0]?.id === 'honest' && command.parameters?.resource) command = {...command, parameters: {...command.parameters, resource: command.parameters.resource.replace(/^https:\/\/[^/]+/, prefix => prefix.toUpperCase())}};
      return client.perform(event, command);
    }};
  } else if (driverKind === 'lab') {
    // This project's MCP client chart (charts/mcp-client.scxml) in the lab's
    // world, through verify/bindings/client-lab.mjs unchanged: the binding
    // bridges the listeners' origins to the real network, which here is the
    // one public origin, dialed at its public address with the system's roots.
    const {createBinding} = await import('../../verify/bindings/client-lab.mjs');
    const {hostname} = new URL(ORIGIN), address = await publicAddress(hostname);
    const shim = {open: () => ({public: {origin: ORIGIN, host: hostname}}), route: (name, portNumber) => name === hostname && (!portNumber || String(portNumber) === '443') ? {address, port: 443} : null};
    const binding = await createBinding({role: 'mcp-client', target, listeners: shim, pki: {ca: tls.rootCertificates.join('\n')}});
    driver = {waiting: () => false, perform: (event, command) => binding.perform(event, command), close: () => binding.close?.()};
  } else driver = manualDriver({rounds, listeners, log});
  if (driver.operatorPath) log('OPERATOR PAGE (open it beside Claude; keep it open): ' + ORIGIN + driver.operatorPath);
  log('MCP server for this run: ' + ORIGIN + MOUNTS.main + '/mcp; rounds: ' + rounds.map(round => round.id).join(', '));
  const network = new PoliteNetwork({budgets: {'claude.ai': 6, [new URL(ORIGIN).hostname]: 30}, log: join(project, 'verify/pilot/log', target.name + '.jsonl'), timeoutMs: 20000, connect: await connectMap(ORIGIN)});
  const implementations = {'urn:verify:listener': listeners, 'urn:verify:crypto': cryptoProbe(), 'urn:verify:client-driver': driver, 'urn:verify:http': httpProbe(network)};
  const contracts = loadContracts(), errors = [], hostRef = {};
  const clock = new SimulatedClock();
  let finish;
  const done = new Promise(resolve => { finish = resolve; });
  const host = new Host(image, {system: 'verify-client-public', datamodel: 'native', clock,
    onDone: (actor, donedata) => finish({donedata}), onError: (actor, error) => finish({error}),
    onHandlerError: error => errors.push('handler: ' + String(error.message || error)),
    ioProcessors: ioProcessors({contracts, implementations, errors, hostRef})});
  hostRef.host = host;
  let last = Date.now();
  const pump = setInterval(() => { const now = Date.now(); if (!driver.waiting()) clock.increment(now - last); last = now; }, 50);
  host.spawn('client-mcp', {params: {target: {name: target.name, role: 'mcp-client', features: target.features || []}}});
  const outcome = await done;
  clearInterval(pump);
  host.close();
  driver.finish?.('done');
  await driver.close?.();
  setTimeout(() => listeners.close(), 30000).unref();
  if (outcome.error) throw outcome.error;
  const {verdicts, rounds: played} = outcome.donedata;
  const skippedClaims = new Set();
  const unchecked = coverage('mcp-client').filter(entry => !verdicts[entry.claim]).map(entry => {
    const round = all.find(candidate => entry.state === candidate.id || String(entry.state).startsWith(candidate.id + '-'));
    const reason = round && SKIPPED[round.id] ? 'not run on the public host: the round "' + round.name + '" ' + SKIPPED[round.id] : round && !keep.includes(round.id) ? 'the round "' + round.name + '" was not chosen for this run' : entry.reason || 'no chart reached a verdict';
    if (round && !keep.includes(round.id)) skippedClaims.add(entry.claim);
    return {claim: entry.claim, reason};
  });
  const result = {target: target.name, role: 'mcp-client', mutant: null, chart: 'verify/charts/client-mcp.scxml', verdicts, rounds: played, unchecked, errors, listenerLog: listeners.log.map(({listener, method, path, status}) => ({listener, method, path, status}))};
  writeEvidence(result);
  log(summaryLine(result));
  return {...result, keep, network: network.summary()};
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const args = process.argv.slice(2), value = name => args.includes(name) ? args[args.indexOf(name) + 1] : null;
  const descriptor = args.find(arg => arg.endsWith('.xml'));
  if (!descriptor) { console.error('usage: node site/public/client-run.mjs site/public/targets/<name>.xml [--driver manual|auto] [--rounds a,b]'); process.exit(2); }
  const stamp = () => new Date().toISOString().slice(11, 19);
  const result = await clientRun(descriptor, {driverKind: value('--driver') || 'manual', only: value('--rounds')?.split(','), log: line => console.log(stamp() + ' ' + line)});
  for (const [claim, verdict] of Object.entries(result.verdicts).sort()) console.log(verdict.status.padEnd(15), claim.padEnd(24), verdict.state, '-', String(verdict.observation).slice(0, 200));
  for (const error of result.errors) console.log('contract error', error.slice(0, 300));
  console.log('evidence/verify-' + result.target + '.xml, build/verify/' + result.target + '.html');
  process.exit(0);
}
