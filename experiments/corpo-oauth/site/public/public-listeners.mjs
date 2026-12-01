// The listener probe (urn:verify:listener, verify/contracts/processors.xsd) on
// the public verifier host: the client verifier's endpoints at public https
// URLs, for an MCP client that runs on someone else's servers (Claude's
// connectors) and so can reach only the internet.
//
// exe.dev's proxy makes one port of the VM public and terminates TLS there,
// with a certificate for the VM's name. So a listener is not a socket with a
// certificate of the verifier's choice but a path prefix of that one origin:
//
//   main    https://ta-oauth-public.exe.xyz/verifier
//   second  https://ta-oauth-public.exe.xyz/verifier-other
//
// and the listener's origin is that prefix. A request is the listener's when
// its path starts with the prefix, or when it is a well-known URI built for an
// issuer or resource under the prefix (RFC 8414 3.1, RFC 9728 3.1: the
// well-known segment inserted before the path); the prefix is cut off, so the
// charts see the paths they would see at an origin of their own. Listeners
// the public host cannot offer (a certificate no client trusts, an internal
// address) get an address under .invalid: the rounds that use them are not
// driven here (site/public/client-run.mjs).
//
// TLS: the proxy accepts TLS 1.2 and 1.3 only (checked with openssl against
// the proxy, site/public/README.md), so a request that reached a listener came
// over TLS 1.2 or later; the version itself is the proxy's to see, and the
// listener reports it as the lowest the proxy accepts.
//
// Two things are added on the way, neither a judgement:
//  - the consent page (consentPage): an authorization request from a browser
//    is shown to the person before the chart answers it, so a person approves
//    as at any authorization server, and every page says it is a test;
//  - the MCP transport (mcpAnswer): the charts answer a call they accept with
//    a tool result; an MCP client first sends initialize, tools/list and
//    notifications, so an accepted call is answered as MCP's streamable HTTP
//    transport has it. A refused call (401, 403, 400) goes back unchanged.
import http from 'node:http';
import {randomBytes, timingSafeEqual} from 'node:crypto';
import {escape, sendPage, readBody} from './page.mjs';

export const MOUNTS = {main: '/verifier', second: '/verifier-other'};
const TLS = {protocol: 'TLSv1.2', cipher: 'terminated at the exe.dev proxy (TLS 1.2 or 1.3)', authorized: false};

// Which listener a request path is for, and the path the chart sees.
export function mapPath(pathname) {
  for (const [listener, prefix] of Object.entries(MOUNTS)) {
    if (pathname === prefix || pathname.startsWith(prefix + '/')) return {listener, path: pathname.slice(prefix.length) || '/'};
    const wellKnown = new RegExp('^/\\.well-known/([^/]+)' + prefix.replace(/[-/]/g, '\\$&') + '(/.*)?$').exec(pathname);
    if (wellKnown) return {listener, path: '/.well-known/' + wellKnown[1] + (wellKnown[2] || '')};
  }
  return null;
}

// MCP's streamable HTTP transport over a chart's answer to an accepted call.
export function mcpAnswer(request, reply) {
  if (reply.status !== 200) return reply;
  if (request.method === 'GET' || request.method === 'DELETE') return {...reply, status: 405, headers: {Allow: 'POST'}, body: ''};
  let message = null;
  try { message = JSON.parse(request.body); } catch { /* not JSON-RPC */ }
  if (!message || typeof message !== 'object' || Array.isArray(message)) return reply;
  const json = body => ({...reply, headers: {...reply.headers, 'Content-Type': 'application/json'}, body: JSON.stringify(body)});
  if (message.id === undefined) return {...reply, status: 202, headers: {}, body: ''};
  const result = value => json({jsonrpc: '2.0', id: message.id, result: value});
  if (message.method === 'initialize') {
    return result({protocolVersion: typeof message.params?.protocolVersion === 'string' ? message.params.protocolVersion : '2025-06-18',
      capabilities: {tools: {listChanged: false}}, serverInfo: {name: 'oauth-verifier-test', title: 'OAuth verifier (test deployment)', version: '0.1.0'},
      instructions: 'A test deployment of an OAuth conformance verifier. Its one tool, whoami, answers with a fixed text. Test data only.'});
  }
  if (message.method === 'tools/list') {
    return result({tools: [{name: 'whoami', title: 'Who am I (test)', description: 'A test tool of the OAuth verifier: it answers with a fixed text. Test data only.', inputSchema: {type: 'object', properties: {}, additionalProperties: false}}]});
  }
  if (message.method === 'ping') return result({});
  if (message.method === 'tools/call') {
    let chart = null;
    try { chart = JSON.parse(reply.body); } catch { /* the chart's text */ }
    return result(chart?.result || {content: [{type: 'text', text: String(reply.body || 'verified')}]});
  }
  if (message.method === 'resources/list') return result({resources: []});
  if (message.method === 'prompts/list') return result({prompts: []});
  return json({jsonrpc: '2.0', id: message.id, error: {code: -32601, message: 'Method not found: ' + String(message.method).slice(0, 80)}});
}

export class PublicListeners {
  // consent: 'person' shows the consent page; 'none' lets the chart answer
  // the authorization request at once (a client whose person is a program
  // with no hands for a page: the lab's, site/public/client-run.mjs --driver lab).
  constructor({origin, port = 18443, timeoutMs = 30000, operator = null, onActivity = () => {}, consent = 'person'}) {
    this.origin = origin; this.port = port; this.timeoutMs = timeoutMs; this.operator = operator; this.onActivity = onActivity; this.consent = consent;
    this.contexts = {}; this.pending = new Map(); this.consents = new Map(); this.counter = 0; this.log = []; this.server = null;
  }
  originOf(label) { return MOUNTS[label] ? this.origin + MOUNTS[label] : 'https://' + label + '.listener.invalid'; }
  async start() {
    this.server = http.createServer({requestTimeout: 60000}, (req, res) => this.request(req, res).catch(error => { if (!res.headersSent) { res.writeHead(error.status || 500, {'content-type': 'text/plain'}); } res.end(); }));
    await new Promise((resolve, reject) => { this.server.once('error', reject); this.server.listen(this.port, '127.0.0.1', resolve); });
  }
  async perform(event, data, context) {
    const label = data && data.label !== undefined ? {label: data.label} : {};
    if (event === 'listener.open') {
      const name = data.label || 'listener-' + (Object.keys(this.contexts).length + 1);
      this.contexts[name] = context;
      return ['listener.opened', {...label, listener: name, url: this.originOf(name) + (data.path || '/')}];
    }
    if (event === 'listener.respond') { this.respond(data); return ['listener.responded', {...label, id: data.id}]; }
    if (event === 'listener.close') { delete this.contexts[data.listener]; return ['listener.closed', {...label, listener: data.listener}]; }
    throw Error('listener: unknown request ' + event);
  }
  async request(req, res) {
    const url = new URL(req.url, this.origin);
    if (url.pathname === '/__alive') { res.writeHead(200); return res.end(); }
    if (url.pathname.startsWith('/verifier-run/') && this.operator) return this.operator(req, res, url);
    const mapped = mapPath(url.pathname);
    if (!mapped || !this.contexts[mapped.listener]) { res.writeHead(404, {'content-type': 'text/plain'}); return res.end('Not found'); }
    const body = (await readBody(req, 1 << 20)).toString('utf8');
    const headers = {};
    for (const [key, value] of Object.entries(req.headers)) if (!/^(x-forwarded-|x-exedev-|x-real-ip|forwarded$|via$)/i.test(key)) headers[key] = Array.isArray(value) ? value.join(', ') : String(value);
    const raw = {listener: mapped.listener, method: req.method, url: mapped.path + url.search, headers, body, tls: TLS};
    // The person approves an authorization request before the chart answers it.
    if (mapped.path === '/__consent' && req.method === 'POST') return this.consented(raw, res);
    if (mapped.path === '/as/authorize' && req.method === 'GET' && this.consent === 'person') return this.consentPage(raw, url, res);
    return this.deliver(raw, res);
  }
  deliver(raw, res, {asPost = false} = {}) {
    const id = 'r' + (++this.counter) + '-' + randomBytes(16).toString('base64url');
    const timer = setTimeout(() => { if (this.pending.delete(id)) { res.writeHead(504, {'content-type': 'text/plain'}); res.end('The verifier did not answer'); } }, this.timeoutMs);
    this.pending.set(id, {res, timer, raw, asPost});
    this.log.push({at: Date.now(), listener: raw.listener, method: raw.method, path: raw.url.split('?')[0], status: null, id});
    this.contexts[raw.listener].deliver('listener.request', {listener: raw.listener, id, method: raw.method, url: raw.url, headers: raw.headers, body: raw.body, tls: raw.tls});
  }
  respond({id, status = 200, headers = {}, body = ''}) {
    const pending = this.pending.get(id);
    if (!pending) throw Error('listener: no request ' + id + ' is waiting');
    this.pending.delete(id); clearTimeout(pending.timer);
    let reply = {status, headers, body: body ?? ''};
    if (pending.raw.url.split('?')[0] === '/mcp') reply = mcpAnswer(pending.raw, reply);
    // A redirect answering the person's approval (a POST) is a 303.
    if (pending.asPost && [301, 302, 307, 308].includes(reply.status)) reply = {...reply, status: 303};
    const entry = this.log.find(candidate => candidate.id === id);
    if (entry) entry.status = reply.status;
    pending.res.writeHead(reply.status, {...reply.headers, 'cache-control': reply.headers['Cache-Control'] || reply.headers['cache-control'] || 'no-store'});
    pending.res.end(reply.body);
    let message = null;
    try { message = JSON.parse(pending.raw.body); } catch { /* not JSON */ }
    this.onActivity({listener: pending.raw.listener, method: pending.raw.method, path: pending.raw.url.split('?')[0], status: reply.status, rpc: message?.method || null});
  }
  consentPage(raw, url, res) {
    const nonce = randomBytes(24).toString('base64url');
    this.consents.set(nonce, {raw, expires: Date.now() + 10 * 60 * 1000});
    for (const [key, entry] of this.consents) if (entry.expires < Date.now()) this.consents.delete(key);
    const query = url.searchParams;
    const redirect = (() => { try { return new URL(query.get('redirect_uri')).host; } catch { return '(none or invalid)'; } })();
    const action = MOUNTS[raw.listener] + '/__consent';
    const redirectOrigin = (() => { try { const target = new URL(query.get('redirect_uri')); return /^https?:$/.test(target.protocol) ? target.origin : target.protocol; } catch { return ''; } })();
    this.onActivity({listener: raw.listener, method: 'GET', path: '/as/authorize', status: 'consent page', rpc: null});
    sendPage(res, 200, 'Approve the test client', `<h1>Approve access for a test client?</h1>
<div class="card"><p>This is the consent page of an OAuth verifier's <strong>test</strong> authorization server. Approving signs in the test user <strong>Alice</strong>; there is no account and no data behind it.</p>
<table><tr><th>Client</th><td><code>${escape(query.get('client_id') || '(none)')}</code></td></tr>
<tr><th>Returns to</th><td><code>${escape(redirect)}</code></td></tr>
<tr><th>Scope</th><td><code>${escape(query.get('scope') || '(none)')}</code></td></tr>
<tr><th>Resource</th><td><code>${escape(query.get('resource') || '(none)')}</code></td></tr></table>
<form method="post" action="${escape(action)}"><input type="hidden" name="nonce" value="${escape(nonce)}">
<button class="primary" name="decision" value="approve">Approve as the test user Alice</button><button name="decision" value="deny">Deny</button></form></div>
<p class="muted">The verifier answers each step of this flow differently on purpose, one round at a time, to see what the client does.</p>`,
      // Browsers apply form-action to the redirect that answers the form: the client's redirect URI.
      {formAction: "'self'" + (redirectOrigin ? ' ' + redirectOrigin : '')});
  }
  consented(raw, res) {
    const form = new URLSearchParams(raw.body);
    const nonce = form.get('nonce') || '';
    let entry = null;
    for (const [key, candidate] of this.consents) {
      const a = Buffer.from(key), b = Buffer.from(nonce);
      if (a.length === b.length && timingSafeEqual(a, b)) { entry = candidate; this.consents.delete(key); break; }
    }
    if (!entry || entry.expires < Date.now()) return sendPage(res, 400, 'Expired', '<h1>This approval has expired</h1><p>Start again from the client.</p>');
    if (form.get('decision') !== 'approve') {
      this.onActivity({listener: raw.listener, method: 'POST', path: '/as/authorize', status: 'denied by the person', rpc: null});
      return sendPage(res, 200, 'Denied', '<h1>Denied</h1><p>Nothing was sent to the client. Tell the verifier\'s operator page what the client did next.</p>');
    }
    return this.deliver(entry.raw, res, {asPost: true});
  }
  requestsSince(at) { return this.log.filter(entry => entry.at >= at).map(({listener, method, path, status}) => ({listener, method, path, status})); }
  async close() {
    for (const [id, pending] of this.pending) { clearTimeout(pending.timer); try { pending.res.writeHead(503); pending.res.end(); } catch { /* gone */ } this.pending.delete(id); }
    if (this.server) await new Promise(resolve => { this.server.close(() => resolve()); this.server.closeAllConnections?.(); });
  }
}
