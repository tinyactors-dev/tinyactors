// The public verifier host's front (docs/PLAN.md, decision 13): the one
// process exe.dev's public proxy reaches (port 8000 of ta-oauth-public; the
// proxy terminates TLS and makes only that port public). It routes by path:
//
//   /                       the landing page: what this host is, and that it is a test deployment
//   /pilot/<name>/client.json  client metadata documents of the signed-in pilots (site/public/clients/)
//   /pilot/<name>/callback  a pilot's redirect URI, and /pilot/run/<token>, a pilot run's operator
//                           page: forwarded to the waiting run (site/public/signed-in.mjs, 127.0.0.1:18500)
//   /verifier/..., /verifier-other/..., /verifier-run/<token>, and /.well-known/<name>/verifier[-other]...
//                           the client verifier while a phase C run is in progress
//                           (site/public/client-run.mjs, 127.0.0.1:18443)
//   everything else         the test provider (site/provider.mjs, complete profile, fixture
//                           sign-in, an MCP resource at /mcp; 127.0.0.1:18788), its HTML pages
//                           marked as a test deployment on the way out
//
// Environment: PUBLIC_ORIGIN (https://ta-oauth-public.exe.xyz), PORT (8000),
// LISTEN_HOST (0.0.0.0: the port is public anyway), PROVIDER_PORT (18788),
// PILOT_PORT (18500), VERIFIER_PORT (18443).
import http from 'node:http';
import {readFileSync, existsSync} from 'node:fs';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {listenAll} from '../lib/listen.mjs';
import {escape, sendPage, sendJSON, NOTICE_HTML} from './page.mjs';

const here = fileURLToPath(new URL('.', import.meta.url));
const origin = process.env.PUBLIC_ORIGIN || 'https://ta-oauth-public.exe.xyz';
const port = Number(process.env.PORT || 8000);
const upstreams = {
  provider: Number(process.env.PROVIDER_PORT || 18788),
  pilot: Number(process.env.PILOT_PORT || 18500),
  verifier: Number(process.env.VERIFIER_PORT || 18443),
};

// Which upstream a path belongs to.
export function route(pathname) {
  if (pathname === '/' || pathname === '/robots.txt') return 'front';
  if (/^\/pilot\/[a-z0-9-]+\/client\.json$/.test(pathname)) return 'front';
  if (pathname.startsWith('/pilot/')) return 'pilot';
  if (/^\/verifier(-other)?(\/|$)/.test(pathname) || pathname.startsWith('/verifier-run/')) return 'verifier';
  if (/^\/\.well-known\/[^/]+\/verifier(-other)?(\/|$)/.test(pathname)) return 'verifier';
  return 'provider';
}

// A client metadata document of a pilot, its URLs on this origin.
function clientDocument(name) {
  const file = join(here, 'clients', name + '.json');
  if (!/^[a-z0-9-]+$/.test(name) || !existsSync(file)) return null;
  return readFileSync(file, 'utf8').replaceAll('{{ORIGIN}}', origin);
}

// A small admission limit: this host is public, its upstreams are a test
// provider and verifier runs, not built for load.
const WINDOW_MS = 60000, PER_CLIENT = 600, TOTAL = 3000;
let windowStart = Date.now(), total = 0;
const perClient = new Map();
function admit(req) {
  const now = Date.now();
  if (now - windowStart > WINDOW_MS) { windowStart = now; total = 0; perClient.clear(); }
  const client = String(req.headers['x-forwarded-for'] || req.socket.remoteAddress || '').split(',')[0].trim();
  const count = (perClient.get(client) || 0) + 1;
  perClient.set(client, count);
  total++;
  return count <= PER_CLIENT && total <= TOTAL;
}

function landing(res) {
  const status = {};
  return Promise.all(['pilot', 'verifier'].map(name => probe(upstreams[name]).then(up => { status[name] = up; }))).then(() => sendPage(res, 200, 'OAuth verifier: public test host', `
<h1>OAuth verifier: public test host</h1>
<p>This host serves an OAuth 2.1 and MCP conformance verifier's test endpoints, so that third-party services and clients can be checked against the specifications. Everything here is a fixture.</p>
<div class="card"><h2>The test provider</h2>
<p>An authorization server, OpenID provider and MCP server (this project's statecharts, the <code>complete</code> profile). Sign-in is a fixture: you choose the test user Alice or Bob, with no password. No account here belongs to a person.</p>
<ul><li>Metadata: <a href="/.well-known/oauth-authorization-server"><code>${escape(origin)}/.well-known/oauth-authorization-server</code></a>, <a href="/.well-known/openid-configuration">OpenID configuration</a></li>
<li>MCP server (protected resource): <code>${escape(origin)}/mcp</code>, its metadata <a href="/.well-known/oauth-protected-resource/mcp"><code>/.well-known/oauth-protected-resource/mcp</code></a></li></ul></div>
<div class="card"><h2>Signed-in pilots</h2>
<p>Client metadata documents the verifier uses as its client identity at third-party authorization servers, and the redirect URIs that receive a test sign-in's authorization response:</p>
<ul><li><a href="/pilot/amp/client.json"><code>/pilot/amp/client.json</code></a> (Amp), <a href="/pilot/standin/client.json"><code>/pilot/standin/client.json</code></a> (this host's own provider, as a stand-in)</li></ul>
<p class="muted">A pilot run: ${status.pilot ? 'in progress' : 'none in progress'}.</p></div>
<div class="card"><h2>The MCP client verifier</h2>
<p>While a run is in progress, <code>${escape(origin)}/verifier/mcp</code> is an MCP server whose authorization server misbehaves on purpose, one round at a time, to see what an MCP client does. Its consent page approves a test user only.</p>
<p class="muted">A client verifier run: ${status.verifier ? 'in progress' : 'none in progress'}.</p></div>
<p class="muted">Source: the corpo-oauth experiment of the tinyactors repository (docs/PLAN.md, decision 13).</p>`));
}

// Is an upstream listening? (a run's process is not always there)
function probe(portNumber) {
  return new Promise(resolve => {
    const request = http.request({host: '127.0.0.1', port: portNumber, method: 'HEAD', path: '/__alive', timeout: 1000}, reply => { reply.resume(); resolve(true); });
    request.on('error', () => resolve(false));
    request.on('timeout', () => { request.destroy(); resolve(false); });
    request.end();
  });
}

const HOP = new Set(['connection', 'keep-alive', 'proxy-connection', 'transfer-encoding', 'upgrade', 'te', 'trailer']);

// Forwards a request to an upstream on loopback. The provider's HTML pages get
// the test-deployment notice right after <body>.
function forward(req, res, name) {
  const headers = {};
  for (const [key, value] of Object.entries(req.headers)) if (!HOP.has(key)) headers[key] = value;
  headers['x-forwarded-host'] = new URL(origin).host;
  headers['x-forwarded-proto'] = 'https';
  const upstream = http.request({host: '127.0.0.1', port: upstreams[name], method: req.method, path: req.url, headers}, reply => {
    const type = String(reply.headers['content-type'] || '');
    const out = {};
    for (const [key, value] of Object.entries(reply.headers)) if (!HOP.has(key)) out[key] = value;
    if (name === 'provider' && type.startsWith('text/html') && !reply.headers['content-encoding']) {
      const chunks = [];
      reply.on('data', chunk => chunks.push(chunk));
      reply.on('end', () => {
        let html = Buffer.concat(chunks).toString('utf8');
        // After <body>, or after the doctype of a page that leaves <body> implied.
        html = /<body[^>]*>/i.test(html) ? html.replace(/<body[^>]*>/i, match => match + NOTICE_HTML)
          : /<!doctype[^>]*>/i.test(html) ? html.replace(/<!doctype[^>]*>/i, match => match + NOTICE_HTML) : NOTICE_HTML + html;
        delete out['content-length'];
        out['content-length'] = Buffer.byteLength(html);
        res.writeHead(reply.statusCode, out);
        res.end(html);
      });
      return;
    }
    res.writeHead(reply.statusCode, out);
    reply.pipe(res);
  });
  upstream.setTimeout(60000, () => upstream.destroy(Error('timeout')));
  upstream.on('error', error => {
    if (res.headersSent) { res.destroy(); return; }
    if (name === 'provider') return sendPage(res, 502, 'The provider is not answering', '<h1>The test provider is not answering</h1><p>It may be restarting; try again in a minute.</p>');
    if (name === 'pilot') return sendPage(res, 404, 'No pilot run', '<h1>No pilot run is waiting</h1><p>No verifier run is waiting for a sign-in now. Nothing was kept from this request.</p>');
    const wantsHTML = String(req.headers.accept || '').includes('text/html');
    if (wantsHTML) return sendPage(res, 503, 'No verifier run', '<h1>No client verifier run is in progress</h1><p>The MCP server at <code>/verifier/mcp</code> exists only while a verifier run is in progress. Nothing was kept from this request.</p>');
    return sendJSON(res, 503, {error: 'temporarily_unavailable', error_description: 'No client verifier run is in progress on this test host'}, {'retry-after': '60'});
  });
  req.pipe(upstream);
}

export function handle(req, res) {
  let url;
  try { url = new URL(req.url, origin); } catch { res.writeHead(400); return res.end(); }
  if (!admit(req)) return sendJSON(res, 429, {error: 'slow_down', error_description: 'This test host admits a limited number of requests a minute'}, {'retry-after': '60'});
  const name = route(url.pathname);
  if (name !== 'front') return forward(req, res, name);
  if (req.method !== 'GET' && req.method !== 'HEAD') { res.writeHead(405, {allow: 'GET, HEAD'}); return res.end(); }
  if (url.pathname === '/robots.txt') { res.writeHead(200, {'content-type': 'text/plain'}); return res.end('User-agent: *\nDisallow: /\n'); }
  if (url.pathname === '/') return landing(res).catch(() => { if (!res.headersSent) res.writeHead(500); res.end(); });
  const document = clientDocument(url.pathname.split('/')[2]);
  if (!document) return sendJSON(res, 404, {error: 'not_found'});
  res.writeHead(200, {'content-type': 'application/json', 'cache-control': 'public, max-age=60', 'x-content-type-options': 'nosniff', 'access-control-allow-origin': '*'});
  return res.end(req.method === 'HEAD' ? undefined : document);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const servers = await listenAll(() => http.createServer({requestTimeout: 60000, headersTimeout: 15000}, handle), port, process.env.LISTEN_HOST || '0.0.0.0');
  console.log(`Public front ${origin} on ${servers.map(server => server.address().address + ':' + port).join(', ')}; provider :${upstreams.provider}, pilot runs :${upstreams.pilot}, client verifier :${upstreams.verifier}`);
  const stop = () => { for (const server of servers) server.close(); process.exit(0); };
  process.on('SIGTERM', stop);
  process.on('SIGINT', stop);
}
