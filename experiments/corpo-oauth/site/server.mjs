// The OAuth lab's site: one Node server, no framework, no build step.
//
//   HOST, PORT         where exe.dev's proxy connects: addresses or interface names
//                      ("127.0.0.1,eth0"), 8000
//   SITE_DATA          a directory outside the project for the verifier's runs
//   PROVIDER_ORIGIN    the live provider's public origin (https://ta-oauth-lab.exe.xyz:8787)
//   PROVIDER_BACKEND   where this server reads its metadata (http://127.0.0.1:18787)
//   OWNER_EMAIL        optional: the owner-only pages also require this exe.dev email
//   SITE_TRUST_LOCAL   "1" for development: treat a request without exe.dev's
//                      headers as the owner's (never on the VM)
//
// exe.dev's proxy keeps the site private to the VM's owner and adds
// X-ExeDev-UserID and X-ExeDev-Email to every request it lets through; the
// owner-only pages (the pilot's findings, verifier runs) also require them,
// so they stay closed if the site is ever made public.
import http from 'node:http';
import {spawn} from 'node:child_process';
import {createReadStream, existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync, appendFileSync} from 'node:fs';
import {extname, join, normalize, resolve} from 'node:path';
import {randomBytes} from 'node:crypto';
import {createGzip, gzipSync} from 'node:zlib';
import {project, charts} from './lib/data.mjs';
import * as pages from './lib/pages.mjs';
import {listenAll} from './lib/listen.mjs';

const HOST = process.env.HOST || '127.0.0.1';
const PORT = Number(process.env.PORT || 8000);
const DATA = process.env.SITE_DATA || join(process.env.HOME || '/tmp', 'site-data');
const RUNS = join(DATA, 'runs');
const PROVIDER_ORIGIN = process.env.PROVIDER_ORIGIN || 'https://ta-oauth-lab.exe.xyz:8787';
const PROVIDER_BACKEND = process.env.PROVIDER_BACKEND || 'http://127.0.0.1:18787';
const OWNER_EMAIL = (process.env.OWNER_EMAIL || '').toLowerCase();
const TRUST_LOCAL = process.env.SITE_TRUST_LOCAL === '1';
const RUN_BUDGET = 200;
const RUN_TIMEOUT_MS = 20 * 60 * 1000;
mkdirSync(RUNS, {recursive: true, mode: 0o700});

const SITE = join(project, 'site/static');
const LAB = join(project, 'build/site-lab');
const DASHBOARD = join(project, 'build/dashboard');
const REPORTS = join(project, 'build/verify');

const TYPES = {
  '.html': 'text/html; charset=utf-8', '.css': 'text/css; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.mjs': 'text/javascript; charset=utf-8',
  '.json': 'application/json; charset=utf-8', '.svg': 'image/svg+xml', '.wasm': 'application/wasm', '.xml': 'application/xml; charset=utf-8',
  '.scxml': 'application/xml; charset=utf-8', '.xsd': 'application/xml; charset=utf-8', '.md': 'text/plain; charset=utf-8', '.txt': 'text/plain; charset=utf-8',
  '.png': 'image/png', '.jpg': 'image/jpeg', '.ico': 'image/x-icon', '': 'text/plain; charset=utf-8',
};

// Content-Security-Policy per kind of page. The lab's engine compiles
// WebAssembly and evaluates the charts' ECMAScript (new Function), so only
// the lab allows both.
const BASE_CSP = "default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; font-src 'self'; connect-src 'self'; object-src 'none'; base-uri 'self'; form-action 'self'; frame-ancestors 'none'";
const CSP = {
  page: BASE_CSP + "; script-src 'self'",
  lab: BASE_CSP + "; script-src 'self' 'unsafe-eval' 'wasm-unsafe-eval'; worker-src 'self' blob:",
  report: "default-src 'none'; style-src 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'",
  svg: "default-src 'none'; style-src 'unsafe-inline'; img-src data:; frame-ancestors 'none'",
};

function securityHeaders(res, kind = 'page') {
  res.setHeader('Content-Security-Policy', CSP[kind]);
  res.setHeader('X-Content-Type-Options', 'nosniff');
  res.setHeader('X-Frame-Options', 'DENY');
  res.setHeader('Referrer-Policy', 'no-referrer');
  res.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
  res.setHeader('Cross-Origin-Resource-Policy', 'same-origin');
  res.setHeader('Permissions-Policy', 'camera=(), microphone=(), geolocation=(), payment=()');
}

function isOwner(req) {
  const user = req.headers['x-exedev-userid'], email = String(req.headers['x-exedev-email'] || '').toLowerCase();
  if (user) return !OWNER_EMAIL || email === OWNER_EMAIL;
  return TRUST_LOCAL;
}

const compressible = type => /^(text\/|application\/(json|xml|javascript)|image\/svg)/.test(type);
const acceptsGzip = res => /\bgzip\b/.test(res.req?.headers['accept-encoding'] || '');

function send(res, status, body, type = 'text/html; charset=utf-8', kind = 'page', cache = 'no-cache') {
  securityHeaders(res, kind);
  const zipped = Buffer.byteLength(body) > 1024 && compressible(type) && acceptsGzip(res);
  const payload = zipped ? gzipSync(body) : body;
  res.writeHead(status, {'content-type': type, 'cache-control': cache, 'content-length': Buffer.byteLength(payload), vary: 'accept-encoding', ...(zipped ? {'content-encoding': 'gzip'} : {})});
  res.end(res.req?.method === 'HEAD' ? undefined : payload);
}
const sendJSON = (res, status, value) => send(res, status, JSON.stringify(value), 'application/json; charset=utf-8');

// A file under root, never outside it.
function inside(root, relative) {
  const path = resolve(root, '.' + normalize('/' + decodeURIComponent(relative)));
  return path === root || path.startsWith(root + '/') ? path : null;
}

function serveFile(req, res, path, kind = 'page', cache = 'public, max-age=300') {
  if (!path || !existsSync(path) || !statSync(path).isFile()) return false;
  const stat = statSync(path);
  const tag = `"${stat.size.toString(16)}-${Math.floor(stat.mtimeMs).toString(16)}"`;
  securityHeaders(res, extname(path) === '.svg' ? 'svg' : kind);
  if (req.headers['if-none-match'] === tag) { res.writeHead(304, {etag: tag}); res.end(); return true; }
  const type = TYPES[extname(path)] || 'application/octet-stream';
  const zipped = stat.size > 1024 && compressible(type) && acceptsGzip(res);
  res.writeHead(200, {'content-type': type, ...(zipped ? {'content-encoding': 'gzip'} : {'content-length': stat.size}), etag: tag, 'cache-control': cache, vary: 'accept-encoding'});
  if (req.method === 'HEAD') { res.end(); return true; }
  if (zipped) createReadStream(path).pipe(createGzip({level: 6})).pipe(res);
  else createReadStream(path).pipe(res);
  return true;
}

// lab.html and dashboard.html are page bodies made to be wrapped by a host:
// their leading <title>, <meta> and <link> lines go into the head. The lab's
// Google Fonts links are dropped (the styles fall back to system fonts, and
// the site loads nothing from third parties).
function wrapBody(file, {title, extraHead = ''}) {
  const text = readFileSync(file, 'utf8');
  const lines = text.split('\n');
  const head = [];
  while (lines.length && /^\s*(<(title|meta|link)\b.*)?$/.test(lines[0])) head.push(lines.shift());
  const kept = head.filter(line => !/fonts\.(googleapis|gstatic)\.com/.test(line) && !/name="claude:/.test(line));
  if (!kept.some(line => /<title>/.test(line))) kept.unshift(`<title>${pages.escape(title)}</title>`);
  const back = '<a class="site-return" href="/" title="Back to the OAuth lab site">◈ OAuth lab</a><style>.site-return{position:fixed;right:12px;bottom:12px;z-index:9999;font:600 12px/1 system-ui,sans-serif;padding:8px 12px;border-radius:99px;background:#1c2a3d;color:#cfe0f7;border:1px solid #37506f;text-decoration:none;box-shadow:0 2px 10px #0004}.site-return:hover{background:#27405f}</style>';
  return `<!doctype html>\n<html lang="en">\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width, initial-scale=1">\n<meta name="referrer" content="no-referrer">\n<link rel="icon" href="/static/icon.svg" type="image/svg+xml">\n${kept.join('\n')}\n${extraHead}</head>\n<body>\n${lines.join('\n')}\n${back}\n</body>\n</html>\n`;
}

// A report from build/verify: links into the registry go to the claims dashboard.
function rewriteReport(text) {
  return text.replace(/href="(?:\.\.\/)*claims\/registry\.xml#([^"]+)"/g, (_, id) => `href="/claims/#claim=${id}"`)
    .replace(/<body>/, '<body><p style="font:13px system-ui;margin:0 0 12px"><a href="/verify/">← The verifier</a></p>');
}

async function providerMetadata() {
  try {
    const response = await fetch(PROVIDER_BACKEND + '/.well-known/openid-configuration', {headers: {host: new URL(PROVIDER_ORIGIN).host}, signal: AbortSignal.timeout(4000)});
    if (!response.ok) return {error: 'HTTP ' + response.status};
    return {metadata: await response.json()};
  } catch (error) { return {error: String(error.cause?.code || error.message || error)}; }
}

// --- Verifier runs ---------------------------------------------------------

let current = null; // {id, child, events: [], listeners: Set, done}

function readRun(id) {
  if (!/^[0-9a-z-]+$/.test(id)) return null;
  const directory = join(RUNS, id);
  if (!existsSync(join(directory, 'request.json'))) return null;
  const request = JSON.parse(readFileSync(join(directory, 'request.json'), 'utf8'));
  const eventsFile = join(directory, 'events.jsonl');
  const events = existsSync(eventsFile) ? readFileSync(eventsFile, 'utf8').split('\n').filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return null; } }).filter(Boolean) : [];
  const finished = events.find(event => event.type === 'finished');
  const failed = events.find(event => event.type === 'error');
  const ended = events.find(event => event.type === 'end');
  const state = current?.id === id && !current.done ? 'running' : finished ? 'finished' : failed ? 'failed' : ended ? 'ended' : 'interrupted';
  const name = events.find(event => event.type === 'descriptor')?.name;
  return {id, directory, request, events, state, counts: finished?.counts, started: request.started, target: request.label, name};
}

function listRuns() {
  return readdirSync(RUNS).sort().reverse().slice(0, 30).map(readRun).filter(Boolean);
}

function httpsURL(value, label) {
  let url;
  try { url = new URL(String(value || '')); } catch { throw Error(label + ' is not a URL'); }
  if (url.protocol !== 'https:') throw Error(label + ' must be an https URL');
  if (url.username || url.password) throw Error(label + ' must not carry credentials');
  return url.href;
}

function startRun(input) {
  if (current && !current.done) throw Object.assign(Error('A run is in progress; one run at a time.'), {status: 409});
  if (input.confirm !== true) throw Error('Confirm that you may test this host.');
  const request = {mode: input.mode === 'manual' ? 'manual' : 'discovery'};
  if (request.mode === 'manual') {
    request.issuer = httpsURL(input.issuer, 'The issuer');
    request.authorizationEndpoint = httpsURL(input.authorizationEndpoint, 'The authorization endpoint');
    request.tokenEndpoint = httpsURL(input.tokenEndpoint, 'The token endpoint');
    if (input.revocationEndpoint) request.revocationEndpoint = httpsURL(input.revocationEndpoint, 'The revocation endpoint');
    request.label = new URL(request.issuer).host;
  } else {
    request.url = httpsURL(input.url, 'The URL');
    request.label = new URL(request.url).host + new URL(request.url).pathname.replace(/\/$/, '');
  }
  if (input.clientId) { if (String(input.clientId).length > 300) throw Error('The client ID is too long'); request.clientId = String(input.clientId); }
  if (input.redirectURI) request.redirectURI = httpsURL(input.redirectURI, 'The redirect URI');
  request.started = new Date().toISOString();
  request.confirmed = true;
  const id = request.started.replace(/[-:]/g, '').replace(/\..*/, '').replace('T', '-').toLowerCase() + '-' + randomBytes(3).toString('hex');
  const directory = join(RUNS, id);
  mkdirSync(directory, {recursive: true, mode: 0o700});
  writeFileSync(join(directory, 'request.json'), JSON.stringify(request, null, 1) + '\n');
  const run = {id, events: [], listeners: new Set(), done: false};
  const record = event => {
    run.events.push(event);
    appendFileSync(join(directory, 'events.jsonl'), JSON.stringify(event) + '\n');
    for (const listener of run.listeners) listener(event);
  };
  const child = spawn(process.execPath, [join(project, 'site/verifier/run-target.mjs'), directory], {cwd: project, env: process.env, stdio: ['ignore', 'pipe', 'pipe']});
  run.child = child;
  let buffer = '', errors = '';
  child.stdout.on('data', chunk => {
    buffer += chunk;
    let at;
    while ((at = buffer.indexOf('\n')) >= 0) {
      const line = buffer.slice(0, at); buffer = buffer.slice(at + 1);
      try { record(JSON.parse(line)); } catch { /* not an event */ }
    }
  });
  child.stderr.on('data', chunk => { errors = (errors + chunk).slice(-4000); });
  const timer = setTimeout(() => { record({at: new Date().toISOString(), type: 'error', text: 'The run took longer than 20 minutes and was stopped.'}); child.kill('SIGTERM'); }, RUN_TIMEOUT_MS);
  child.on('close', code => {
    clearTimeout(timer);
    if (code !== 0 && errors && !run.events.some(event => event.type === 'error')) record({at: new Date().toISOString(), type: 'error', text: errors.split('\n').filter(Boolean).slice(-3).join(' ')});
    run.done = true;
    record({at: new Date().toISOString(), type: 'end', code});
  });
  current = run;
  return id;
}

function streamEvents(req, res, id) {
  const run = current?.id === id ? current : null;
  const stored = run ? null : readRun(id);
  if (!run && !stored) return send(res, 404, 'No such run', 'text/plain; charset=utf-8');
  securityHeaders(res);
  res.writeHead(200, {'content-type': 'text/event-stream; charset=utf-8', 'cache-control': 'no-store', 'x-accel-buffering': 'no'});
  const write = event => res.write(`data: ${JSON.stringify(event)}\n\n`);
  const events = run ? run.events : stored.events;
  for (const event of events) write(event);
  if (!run || run.done) { if (!events.some(event => event.type === 'end')) write({type: 'end', code: null}); return res.end(); }
  const listener = event => { write(event); if (event.type === 'end') res.end(); };
  run.listeners.add(listener);
  const keepAlive = setInterval(() => res.write(': keep-alive\n\n'), 20000);
  req.on('close', () => { run.listeners.delete(listener); clearInterval(keepAlive); });
}

async function readBody(req, limit = 8192) {
  let body = '';
  for await (const chunk of req) { body += chunk; if (body.length > limit) throw Object.assign(Error('Request too large'), {status: 413}); }
  return body;
}

// A state-changing request must come from this site's own pages.
function sameOrigin(req) {
  const origin = req.headers.origin;
  if (!origin) return false;
  const host = req.headers['x-forwarded-host'] || req.headers.host;
  try { return new URL(origin).host === host; } catch { return false; }
}

// --- Routes ----------------------------------------------------------------

async function route(req, res) {
  const url = new URL(req.url, 'http://site');
  const path = url.pathname;
  const owner = isOwner(req);
  if (!['GET', 'HEAD', 'POST'].includes(req.method)) { res.setHeader('allow', 'GET, HEAD, POST'); return send(res, 405, 'Method not allowed', 'text/plain'); }
  if (req.method === 'POST' && path !== '/verify/api/runs') return send(res, 405, 'Method not allowed', 'text/plain');

  if (path === '/') return send(res, 200, pages.home());
  if (path === '/healthz') return send(res, 200, 'ok', 'text/plain');
  if (path.startsWith('/static/')) return serveFile(req, res, inside(SITE, path.slice(8))) || send(res, 404, pages.notFound(path));
  if (path === '/favicon.ico') { res.writeHead(301, {location: '/static/icon.svg'}); return res.end(); }

  for (const prefix of ['/lab', '/claims', '/charts', '/stages', '/verify', '/provider', '/about', '/verify/run', '/verify/pilot']) {
    if (path === prefix) { res.writeHead(301, {location: prefix + '/' + url.search}); return res.end(); }
  }

  if (path === '/lab/') {
    if (!existsSync(join(LAB, 'lab.html'))) return send(res, 503, pages.notFound(path));
    return send(res, 200, wrapBody(join(LAB, 'lab.html'), {title: 'OAuth Lab'}), undefined, 'lab');
  }
  if (path.startsWith('/lab/')) return serveFile(req, res, inside(LAB, path.slice(5)), 'lab') || send(res, 404, pages.notFound(path));

  if (path === '/claims/') {
    if (!existsSync(join(DASHBOARD, 'dashboard.html'))) return send(res, 503, pages.notFound(path));
    return send(res, 200, wrapBody(join(DASHBOARD, 'dashboard.html'), {title: 'Claims'}));
  }
  // The dashboard's live layer (its local server's event stream) is absent
  // here: 204 tells EventSource not to reconnect.
  if (path === '/claims/events') { securityHeaders(res); res.writeHead(204); return res.end(); }
  if (path.startsWith('/claims/')) return serveFile(req, res, inside(DASHBOARD, path.slice(8)), 'page', 'no-cache') || send(res, 404, pages.notFound(path));

  if (path === '/charts/') return send(res, 200, pages.chartsPage());
  let match;
  if ((match = /^\/charts\/([a-z0-9-]+)\/$/.exec(path))) { const body = pages.chartPage(match[1]); return body ? send(res, 200, body) : send(res, 404, pages.notFound(path)); }
  if ((match = /^\/charts\/([a-z0-9-]+)\.svg$/.exec(path))) return serveFile(req, res, join(LAB, 'lab/diagrams', match[1] + '.svg')) || send(res, 404, 'No diagram', 'text/plain');
  if ((match = /^\/charts\/([a-z0-9-]+)\.scxml$/.exec(path)) && charts().some(chart => chart.name === match[1])) return serveFile(req, res, join(project, 'charts', match[1] + '.scxml'), 'report');
  if ((match = /^\/scenarios\/([a-z0-9-]+)\/$/.exec(path))) { const body = pages.scenarioPage(match[1] + '.xml'); return body ? send(res, 200, body) : send(res, 404, pages.notFound(path)); }
  if (path === '/stages/') return send(res, 200, pages.stagesPage());
  if (path === '/about/') return send(res, 200, pages.aboutPage());

  if (path === '/verify/') return send(res, 200, pages.verifyPage({owner}));
  if ((match = /^\/verify\/reports\/([a-z0-9-]+)\.html$/.exec(path))) {
    if (match[1].startsWith('pilot-') && !owner) return send(res, 403, pages.forbidden(path));
    const file = join(REPORTS, match[1] + '.html');
    return existsSync(file) ? send(res, 200, rewriteReport(readFileSync(file, 'utf8')), undefined, 'report') : send(res, 404, pages.notFound(path));
  }
  if ((match = /^\/verify\/coverage\/(server|client)\/$/.exec(path))) { const body = pages.coveragePage(match[1]); return body ? send(res, 200, body) : send(res, 404, pages.notFound(path)); }

  // Owner only from here on.
  if (path.startsWith('/verify/pilot/') || path.startsWith('/verify/run') || path.startsWith('/verify/api/')) {
    if (!owner) return send(res, 403, pages.forbidden(path));
    if (path === '/verify/pilot/') return send(res, 200, pages.pilotPage());
    if (path === '/verify/run/') return send(res, 200, pages.runFormPage({runs: listRuns(), running: current && !current.done ? current.id : null, budget: RUN_BUDGET}));
    if (path === '/verify/api/runs' && req.method === 'POST') {
      if (!sameOrigin(req) || !/^application\/json\b/.test(req.headers['content-type'] || '')) return sendJSON(res, 403, {error: 'Requests must come from this site\'s run page.'});
      try {
        const input = JSON.parse(await readBody(req));
        return sendJSON(res, 202, {id: startRun(input)});
      } catch (error) { return sendJSON(res, error.status || 400, {error: String(error.message || error)}); }
    }
    if ((match = /^\/verify\/api\/runs\/([0-9a-z-]+)\/events$/.exec(path))) return streamEvents(req, res, match[1]);
    if ((match = /^\/verify\/runs\/([0-9a-z-]+)\/(report|target\.xml|evidence\.xml)?$/.exec(path))) {
      const run = readRun(match[1]);
      if (!run) return send(res, 404, pages.notFound(path));
      if (!match[2]) return send(res, 200, pages.runPage(run, RUN_BUDGET));
      if (match[2] === 'target.xml') return serveFile(req, res, join(run.directory, 'target.xml'), 'report', 'no-cache') || send(res, 404, pages.notFound(path));
      if (!run.name) return send(res, 404, pages.notFound(path));
      if (match[2] === 'evidence.xml') return serveFile(req, res, join(run.directory, 'evidence', `verify-${run.name}.xml`), 'report', 'no-cache') || send(res, 404, pages.notFound(path));
      const file = join(run.directory, 'build/verify', run.name + '.html');
      return existsSync(file) ? send(res, 200, rewriteReport(readFileSync(file, 'utf8')), undefined, 'report') : send(res, 404, pages.notFound(path));
    }
  }

  if (path === '/provider/') return send(res, 200, pages.providerPage({origin: PROVIDER_ORIGIN, ...(await providerMetadata())}));
  return send(res, 404, pages.notFound(path));
}

const handler = (req, res) => {
  route(req, res).catch(error => {
    console.error(new Date().toISOString(), req.method, req.url, error.stack || error);
    if (!res.headersSent) send(res, 500, 'Internal error', 'text/plain'); else res.end();
  });
};
const servers = await listenAll(() => http.createServer({requestTimeout: 30000, headersTimeout: 15000}, handler), PORT, HOST);
console.log(`OAuth lab site on ${servers.map(server => server.address().address + ':' + PORT).join(', ')} (project ${project}; runs in ${RUNS})`);
const stop = () => { if (current && !current.done) current.child.kill('SIGTERM'); for (const server of servers) server.close(); setTimeout(() => process.exit(0), 500).unref(); };
process.on('SIGTERM', stop);
process.on('SIGINT', stop);
