// The presence server, run here against two tabs: it starts server.mjs on
// a free port, and checks what a browser relies on.
//   - the Origin check and the ticket (a forged one and a reused one refused);
//   - welcome, then trips for both ants;
//   - a greeting reaches the other tab as its country;
//   - a duplicated tab (the same tab id while connected) is refused;
//   - a reload within the grace gets the same ant back;
//   - /health counts them;
//   - the soak's feed: an unsigned, replayed or forged push refused, a field
//     outside the feed's refused, a viewer of another origin refused, and a
//     viewer gets the state, each sample live, and a run's curves.
// Prints one line per check; exits 1 on the first that fails.
//   node smoke.mjs                       (against a server it starts, with its default ORIGINS)
//   node smoke.mjs wss://host [origin]   (against a running one: TICKET_KEY must match it)
import { spawn } from 'node:child_process';
import crypto from 'node:crypto';
import { WebSocket } from 'ws';
import { issue } from './ticket.mjs';

const KEY = process.env.TICKET_KEY ?? 'smoke-test-key';
const SOAK_KEY = process.env.SOAK_WATCH_KEY ?? 'smoke-soak-key';
const ORIGIN = process.argv[3] ?? 'https://tinyactors.dev';
const ALIAS = 'https://www.tinyactors.dev'; // redirects to ORIGIN; a tab opened before the redirect still connects
let url = process.argv[2], server;
const withoutOrigins = ({ ORIGINS, ...env }) => env; // the server's default ORIGINS is what is checked
if (!url) {
  server = spawn(process.execPath, [new URL('./server.mjs', import.meta.url).pathname], { env: { ...withoutOrigins(process.env), PORT: '0', TICKET_KEY: KEY, SOAK_WATCH_KEY: SOAK_KEY }, stdio: ['ignore', 'pipe', 'inherit'] });
  url = await new Promise((resolve, reject) => {
    server.stdout.on('data', (data) => { const m = /listening on (\d+)/.exec(String(data)); if (m) resolve(`ws://127.0.0.1:${m[1]}`); });
    server.on('exit', (code) => reject(new Error(`server exited ${code}`)));
  });
}
const ok = (what) => console.log(`ok: ${what}`);
const fail = (what) => { console.log(`FAILED: ${what}`); server?.kill(); process.exit(1); };
const tab = () => 'smoke' + Math.random().toString(36).slice(2, 12);

function open(origin = ORIGIN, path = '') {
  const socket = new WebSocket(url + path, { origin });
  const inbox = [];
  const waiters = [];
  socket.on('message', (raw) => {
    const message = JSON.parse(String(raw));
    const messages = message.t === 'batch' ? message.m : [message];
    for (const m of messages) { inbox.push(m); for (const w of [...waiters]) if (w.test(m)) { waiters.splice(waiters.indexOf(w), 1); w.resolve(m); } }
  });
  const closed = new Promise((resolve) => socket.on('close', (code) => resolve(code)));
  const opened = new Promise((resolve, reject) => { socket.on('open', resolve); socket.on('unexpected-response', (_, response) => reject(response.statusCode)); socket.on('error', () => {}); });
  return {
    socket, closed, opened, inbox,
    send: (m) => socket.send(JSON.stringify(m)),
    wait: (test, ms = 15_000) => {
      const found = inbox.find(test);
      if (found) return Promise.resolve(found);
      return new Promise((resolve, reject) => { const w = { test, resolve }; waiters.push(w); setTimeout(() => reject(new Error('timed out')), ms); });
    },
  };
}

// The Origin check
const stranger = open('https://example.com');
const status = await stranger.opened.then(() => 'opened', (code) => code);
status === 403 ? ok('a page of another origin is refused (403)') : fail(`another origin: ${status}`);
for (const origin of process.argv[3] ? [ORIGIN] : [ORIGIN, ALIAS]) {
  const page = open(origin);
  const opened = await page.opened.then(() => 'opened', (code) => code);
  opened === 'opened' ? ok(`a page of ${origin} is let in`) : fail(`${origin}: ${opened}`);
  page.socket.close();
}

// A forged ticket, then a good one used twice
const forged = open();
await forged.opened;
forged.send({ t: 'hello', ticket: await issue('not-the-key', 'EE'), tab: tab() });
(await forged.closed) === 4001 ? ok('a ticket signed with another key is refused') : fail('forged ticket');

const ticketA = await issue(KEY, 'EE');
const a = open(); await a.opened;
const tabA = tab();
a.send({ t: 'hello', ticket: ticketA, tab: tabA });
const welcomeA = await a.wait((m) => m.t === 'welcome');
ok(`tab A welcomed as ant ${welcomeA.you}, from EE`);
const replay = open(); await replay.opened;
replay.send({ t: 'hello', ticket: ticketA, tab: tab() });
(await replay.closed) === 4001 ? ok('a ticket used once is refused the second time') : fail('ticket replay');

const b = open(); await b.opened;
b.send({ t: 'hello', ticket: await issue(KEY, 'DE'), tab: tab() });
const welcomeB = await b.wait((m) => m.t === 'welcome');
welcomeB.ants.some(([h]) => h === welcomeA.you) ? ok(`tab B welcomed as ant ${welcomeB.you}, and sees ant ${welcomeA.you}`) : fail('B does not see A');
await a.wait((m) => m.t === 'trip' && m.trip[0] === welcomeB.you);
ok('tab A gets the trips of ant B');

// A greeting from A to B
a.send({ t: 'greet', h: welcomeB.you });
const greeted = await b.wait((m) => m.t === 'greeted', 30_000);
greeted.country === 'EE' ? ok('B is told: an ant from EE greets you') : fail(`greeted: ${JSON.stringify(greeted)}`);
await a.wait((m) => m.t === 'greet' && m.a === welcomeA.you && m.b === welcomeB.you);
ok('A sees the two ants touch antennae');

// A duplicated tab
const dup = open(); await dup.opened;
dup.send({ t: 'hello', ticket: await issue(KEY, 'EE'), tab: tabA });
(await dup.closed) === 4009 ? ok('a second connection with a connected tab id is refused') : fail('duplicate tab');

// A reload within the grace
a.socket.close();
await a.closed;
await new Promise((resolve) => setTimeout(resolve, 300));
const again = open(); await again.opened;
again.send({ t: 'hello', ticket: await issue(KEY, 'EE'), tab: tabA });
const welcomeAgain = await again.wait((m) => m.t === 'welcome');
welcomeAgain.you === welcomeA.you ? ok(`a reload gets its ant back (ant ${welcomeAgain.you})`) : fail('reload');

// Health
const health = await (await fetch(url.replace(/^ws/, 'http') + '/health')).json();
health.connected === 2 && health.ants === 2 ? ok('/health: 2 tabs connected, 2 ants') : fail(`health: ${JSON.stringify(health)}`);

// The soak's feed (soak.mjs), as tools/soak/lib/publish.mjs signs it
const http = url.replace(/^ws/, 'http');
let clock = Date.now();
const signature = (body, key = SOAK_KEY, t = ++clock) => `t=${t},s=${crypto.createHmac('sha256', key).update(`${t}.${body}`).digest('hex')}`;
const pushed = async (message, header) => {
  const body = JSON.stringify(message);
  const response = await fetch(`${http}/soak/push`, { method: 'POST', headers: { 'x-soak-signature': header ?? signature(body) }, body });
  return { status: response.status, body: await response.json() };
};
const run = { id: '20261212T100000-napi-node', sha: 'abc1234', stream: 'main', profile: 'napi-node', label: 'Node-API · V8', targetDuration: 300, population: 3000, startedAt: '2026-12-12T10:00:00.000Z' };
const soakStatus = { sha: 'abc1234', release: '0.6.0', paused: false, durationSec: 300, intervalSec: 1800, totals: { runs: 1, passed: 1, failed: 0 }, host: { hostname: 'ta-soak', cpus: 2, totalMemMB: 7943 } };
(await pushed({ t: 'sample', id: run.id, s: { t: 1 } })).body.fresh ? ok('soak: before any state, the feed asks for it') : fail('soak: fresh');
(await pushed({ t: 'status', status: soakStatus }, 't=1,s=' + '0'.repeat(64))).status === 401 ? ok('soak: an unsigned push is refused (401)') : fail('soak: unsigned');
const stateBody = JSON.stringify({ t: 'state', status: soakStatus, runs: [], latest: null, active: { run, samples: [{ t: 1, rssBytes: 1e8 }] } });
(await pushed(null, signature(stateBody, 'not-the-key'))).status === 401 ? ok('soak: a push signed with another key is refused') : fail('soak: forged');
const stateHeader = signature(stateBody);
const first = await fetch(`${http}/soak/push`, { method: 'POST', headers: { 'x-soak-signature': stateHeader }, body: stateBody });
first.status === 200 ? ok('soak: a signed state is taken') : fail(`soak: state ${first.status}`);
const replayed = await fetch(`${http}/soak/push`, { method: 'POST', headers: { 'x-soak-signature': stateHeader }, body: stateBody });
replayed.status === 401 ? ok('soak: the same push again is refused') : fail(`soak: replay ${replayed.status}`);
(await pushed({ t: 'start', run: { ...run, label: '<img src=x onerror=alert(1)>\n' } })).status === 400 ? ok('soak: a label with a control character is refused (400)') : fail('soak: label');
(await pushed({ t: 'sample', id: run.id, s: { t: 2, rssBytes: '1e8' } })).status === 400 ? ok('soak: a sample field that is not a number is refused') : fail('soak: sample');

const stranger2 = open('https://example.com', '/soak');
(await stranger2.opened.then(() => 'opened', (code) => code)) === 403 ? ok('soak: a viewer of another origin is refused (403)') : fail('soak: viewer origin');
const viewer = open(ORIGIN, '/soak'); await viewer.opened;
const state = await viewer.wait((m) => m.t === 'state');
state.active?.samples.length === 1 && state.status.host.hostname === 'ta-soak' ? ok('soak: a viewer starts from the state') : fail(`soak: welcome ${JSON.stringify(state)}`);
await pushed({ t: 'sample', id: run.id, s: { t: 2, rssBytes: 1.1e8, logs: 'secret' } });
const live = await viewer.wait((m) => m.t === 'sample' && m.s.t === 2);
live.s.logs === undefined ? ok('soak: a viewer gets each sample, without fields outside the feed') : fail(`soak: sample ${JSON.stringify(live)}`);
const record = { ...run, ok: true, duration: 300, finishedAt: '2026-12-12T10:05:00.000Z', checks: [{ name: 'region fixed', ok: true, detail: '1 → 1 MB' }] };
await pushed({ t: 'end', run: record, samples: [{ t: 1 }, { t: 2 }] });
await viewer.wait((m) => m.t === 'end');
viewer.send({ t: 'series', id: run.id });
const series = await viewer.wait((m) => m.t === 'series');
series.samples?.length === 2 && series.run.checks.length === 1 ? ok('soak: a viewer opens a completed run\'s curves') : fail(`soak: series ${JSON.stringify(series)}`);
viewer.socket.close();

again.send({ t: 'leave' });
b.send({ t: 'leave' });
await Promise.all([again.closed, b.closed]);
server?.kill();
process.exit(0);
