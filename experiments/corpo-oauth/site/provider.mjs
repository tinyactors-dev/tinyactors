// The live test provider: server.mjs's startServer in the complete profile,
// behind exe.dev's TLS proxy at PUBLIC_ORIGIN (https://ta-oauth-lab.exe.xyz:8787).
//
//   PUBLIC_ORIGIN       the issuer, an exact https origin (required)
//   PROVIDER_DATA       a directory outside the project, mode 700: keys/ and provider.sqlite
//   LISTEN_HOST, PORT   where exe.dev's proxy connects: addresses or interface names (127.0.0.1,eth0), 8787
//   BACKEND_PORT        the loopback port startServer listens on (18787)
//
// startServer binds loopback only and accepts the issuer's Host, so a small
// forwarder listens where the proxy connects and passes each request on
// unchanged. The proxy terminates TLS (docs/PRODUCTION.md: "Put a trusted HTTPS
// frontend in front of it, with a certificate matching the exact public
// origin"); the issuer is configuration, never read from a forwarded header.
//
// Sign-in is a fixture: Google's fixture refuses a non-loopback issuer, so this
// file supplies the trusted authentication processor (docs/IO-PROCESSORS.md,
// authentication.start/complete) with a page that signs a test user in with one
// click. It authenticates nobody: this deployment is for testing clients, not
// for real accounts.
import http from 'node:http';
import {randomBytes, timingSafeEqual} from 'node:crypto';
import {chmodSync, mkdirSync} from 'node:fs';
import {join} from 'node:path';
import {startServer} from '../server.mjs';
import {listenAll} from './lib/listen.mjs';

const origin = process.env.PUBLIC_ORIGIN;
if (!origin) throw Error('Set PUBLIC_ORIGIN, the provider\'s public https origin');
const data = process.env.PROVIDER_DATA || join(process.env.HOME || '/tmp', 'provider-data');
const listenHost = process.env.LISTEN_HOST || '127.0.0.1';
const port = Number(process.env.PORT || 8787);
const backendPort = Number(process.env.BACKEND_PORT || 18787);
mkdirSync(join(data, 'keys'), {recursive: true, mode: 0o700});
chmodSync(data, 0o700);
chmodSync(join(data, 'keys'), 0o700);

export const TEST_USERS = {alice: 'Alice (test user)', bob: 'Bob (test user)'};
const pending = new Map(); // state -> {callbackUri, issuer, expires, code?, user?}
const PENDING_MS = 10 * 60 * 1000;
const sweep = () => { const now = Date.now(); for (const [state, entry] of pending) if (entry.expires < now) pending.delete(state); };

const authentication = {
  async start(request) {
    sweep();
    if (pending.size > 1000) return {state: request.state, ok: false, error: 'temporarily_unavailable'};
    // Silent authentication needs a session this fixture does not keep.
    if (request.prompt === 'none') return {state: request.state, ok: false, error: 'login_required'};
    pending.set(request.state, {callbackUri: request.callbackUri, issuer: request.issuer, expires: Date.now() + PENDING_MS});
    return {state: request.state, redirect_uri: origin + '/fixture/sign-in?state=' + encodeURIComponent(request.state)};
  },
  async complete({state, callback}) {
    const entry = pending.get(state);
    pending.delete(state);
    const code = typeof callback?.code === 'string' ? Buffer.from(callback.code) : Buffer.alloc(0);
    if (!entry || !entry.code || code.length !== entry.code.length || !timingSafeEqual(code, entry.code)) return {state, ok: false, error: 'authentication_failed'};
    return {state, ok: true, issuer: entry.issuer, subject: 'fixture-' + entry.user, auth_time: Math.floor(Date.now() / 1000), reauthenticated: true};
  },
};

const app = await startServer({
  port: backendPort, origin, authorizationProfile: 'complete',
  database: join(data, 'provider.sqlite'), keyDirectory: join(data, 'keys'),
  authenticationProcessorImpl: authentication,
});

const escape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');
const page = (title, body) => `<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>${escape(title)}</title>
<style>:root{color-scheme:light dark;--bg:#f6f7f9;--fg:#1b2028;--muted:#5d6876;--line:#d5dbe3;--card:#fff;--accent:#2b6fd6;--warn:#8a5a00;--warn-bg:#fff4d6}@media (prefers-color-scheme:dark){:root{--bg:#101317;--fg:#e5e9ed;--muted:#97a2ae;--line:#2a3038;--card:#181d23;--accent:#79aef7;--warn:#ecc569;--warn-bg:#2c2414}}body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.6 system-ui,sans-serif}main{max-width:520px;margin:8vh auto;padding:0 16px}.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:24px}.warn{background:var(--warn-bg);color:var(--warn);border-radius:6px;padding:10px 14px;font-size:14px}button{font:inherit;display:block;width:100%;margin:10px 0;padding:12px;border-radius:8px;border:1px solid var(--line);background:var(--bg);color:var(--fg);cursor:pointer}button:hover{border-color:var(--accent)}small{color:var(--muted)}</style></head><body><main>${body}</main></body></html>`;

function headers(res) {
  res.setHeader('Content-Security-Policy', "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'");
  res.setHeader('X-Content-Type-Options', 'nosniff');
  res.setHeader('Referrer-Policy', 'no-referrer');
  res.setHeader('Cache-Control', 'no-store');
}

async function signIn(req, res, url) {
  headers(res);
  if (req.method === 'GET') {
    const state = url.searchParams.get('state') || '';
    if (!pending.has(state)) { res.writeHead(400, {'content-type': 'text/html; charset=utf-8'}); return res.end(page('Expired', '<div class="card"><h1>This sign-in has expired</h1><p>Start again from the client.</p></div>')); }
    res.writeHead(200, {'content-type': 'text/html; charset=utf-8'});
    return res.end(page('Fixture sign-in', `<div class="card"><h1>Fixture sign-in</h1>
<p class="warn">Test deployment. There are no real accounts here: choosing a user signs that test user in, with no password. Do not use this provider for anything real.</p>
<form method="post" action="/fixture/sign-in"><input type="hidden" name="state" value="${escape(state)}">
${Object.entries(TEST_USERS).map(([id, name]) => `<button name="user" value="${id}">Continue as ${escape(name)}</button>`).join('')}
</form><small>The provider then asks for consent as it would after a real sign-in.</small></div>`));
  }
  if (req.method !== 'POST') { res.writeHead(405, {allow: 'GET, POST'}); return res.end(); }
  let body = '';
  for await (const chunk of req) { body += chunk; if (body.length > 4096) { res.writeHead(413); return res.end(); } }
  const form = new URLSearchParams(body);
  const state = form.get('state') || '', user = form.get('user') || '';
  const entry = pending.get(state);
  if (!entry || entry.code || !(user in TEST_USERS)) { res.writeHead(400, {'content-type': 'text/plain'}); return res.end('This sign-in has expired or was already used.'); }
  entry.code = Buffer.from(randomBytes(24).toString('base64url'));
  entry.user = user;
  const target = new URL(entry.callbackUri);
  target.searchParams.set('state', state);
  target.searchParams.set('code', entry.code.toString());
  res.writeHead(303, {location: target.href});
  res.end();
}

const forward = (req, res) => {
  const url = new URL(req.url, origin);
  if (url.pathname === '/fixture/sign-in') return signIn(req, res, url).catch(() => { if (!res.headersSent) res.writeHead(500); res.end(); });
  const upstream = http.request({host: '127.0.0.1', port: backendPort, method: req.method, path: req.url,
    headers: {...req.headers, host: new URL(origin).host}}, reply => { res.writeHead(reply.statusCode, reply.rawHeaders); reply.pipe(res); });
  upstream.on('error', () => { if (!res.headersSent) res.writeHead(502, {'content-type': 'text/plain'}); res.end('The provider is not answering.'); });
  req.pipe(upstream);
};
const forwarders = await listenAll(() => http.createServer({requestTimeout: 30000, headersTimeout: 10000}, forward), port, listenHost);
console.log(`Provider ${origin} (complete profile, fixture sign-in) on ${forwarders.map(server => server.address().address + ':' + port).join(', ')} -> 127.0.0.1:${backendPort}; data in ${data}`);

const stop = async () => { for (const server of forwarders) server.close(); await app.close(); process.exit(0); };
process.on('SIGTERM', stop);
process.on('SIGINT', stop);
