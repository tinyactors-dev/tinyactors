// The HTTP server: MCP over Streamable HTTP at /mcp and at / (stateless:
// each POST is one JSON-RPC exchange, answered as JSON; both the 2026-07-28
// revision, with server/discover and the per-request _meta envelope, and the
// 2025 revisions, with initialize), the OAuth authorization
// server around it, the stand-in login (no GitHub App configured), PUT
// /uploads/<id>, signed downloads at /files/<key>, and /healthz.
//
// OAuth, as MCP's authorization asks (protected resource metadata, RFC
// 9728; authorization server metadata, RFC 8414; PKCE with S256; the
// resource parameter, RFC 8707) with both ways a client identifies
// itself: dynamic client registration (RFC 7591, POST /register) and a
// client ID metadata document (a client_id that is an https URL whose
// JSON names it and its redirect URIs). Claude's connectors use either.

import { createServer } from 'node:http';
import { existsSync, readFileSync } from 'node:fs';
import { randomBytes } from 'node:crypto';
import { DatabaseSync } from 'node:sqlite';
import { crc32 } from 'node:zlib';
import { createMcpHandler, isLegacyRequest, ProtocolError, ProtocolErrorCode, ResourceNotFoundError, Server }
  from '@modelcontextprotocol/server';
import { NodeStreamableHTTPServerTransport, toNodeHandler, toWebRequest } from '@modelcontextprotocol/node';
import * as z from 'zod/v4';
import { INSTRUCTIONS, TOOLS } from './gateway.mjs';
import { APP_URI, REPOSITORIES_URI, summarize } from './tools.mjs';
import { APP, REPOSITORIES_APP } from './app/index.mjs';
import { requestTrace } from './host.mjs';
import { CACHE_SCOPE, contentOf, EXTENSION, resourceOf, TTL_MS } from './skills.mjs';

const VERSION = '0.1.0';

// A tool's result as MCP carries it: its structured content (the data, per
// its outputSchema) and a line of text for people; an error is both too.
export async function toolResult(gateway, caller, name, args) {
  const answer = await gateway.callTool(name, args ?? {}, caller);
  const structured = answer.error ? { error: answer.error } : answer.result;
  return { content: [{ type: 'text', text: summarize(name, structured) }], structuredContent: structured,
           ...(answer.error ? { isError: true } : {}) };
}
const LIMIT = 1024 * 1024;   // a JSON or form body; uploads stream past it

// The MCP Skills extension (io.modelcontextprotocol/skills, Beta;
// modelcontextprotocol/ext-skills, specification/beta/skills.mdx): its three
// methods are custom request handlers serving lib/skills.mjs's manifest, and
// it is declared in the capabilities initialize and server/discover return.
// The SDK's own SkillsExtension (@modelcontextprotocol/server/ext/skills)
// is not used: it attaches to an McpServer, builds its own catalog (its own
// MIME types, cursors and messages) and lists skills through a resource
// template, so every listing would differ from what the tools list_skills
// and get_skill serve from the one manifest. A request may carry the
// 2026-07-28 revision's params._meta or none.
const params = (shape) => z.looseObject({ _meta: z.any().optional(), ...shape });
export const CAPABILITIES = { tools: {}, resources: {}, extensions: { [EXTENSION]: { directoryRead: true } } };

// One page of `items` from `cursor` (an opaque offset); entries are never split.
function page(items, cursor, size) {
  let start = 0;
  if (cursor !== undefined) {
    start = /^[0-9]+$/.test(Buffer.from(cursor, 'base64url').toString()) ? Number(Buffer.from(cursor, 'base64url').toString()) : -1;
    if (start < 0 || start > items.length) throw new ProtocolError(ProtocolErrorCode.InvalidParams, `not a cursor of this listing: ${cursor}`);
  }
  const end = Math.min(items.length, start + size);
  return { items: items.slice(start, end), ...(end < items.length ? { nextCursor: Buffer.from(String(end)).toString('base64url') } : {}) };
}

// The OAuth clients: registered ones in SQLite, metadata documents fetched and kept a while.
class Clients {
  constructor(path, fetcher = globalThis.fetch) {
    this.database = new DatabaseSync(path);
    this.database.exec('CREATE TABLE IF NOT EXISTS clients (id TEXT PRIMARY KEY, metadata TEXT NOT NULL, at INTEGER NOT NULL)');
    this.fetch = fetcher;
    this.documents = new Map();   // url -> {metadata, until}
    this.own = () => [];          // the documents this server serves itself, never fetched
  }
  register(metadata) {
    const uris = metadata.redirect_uris;
    if (!Array.isArray(uris) || uris.length === 0 || !uris.every(okRedirect)) return null;
    const id = `client-${randomBytes(12).toString('hex')}`;
    const kept = { client_name: String(metadata.client_name ?? ''), redirect_uris: uris.map(String) };
    this.database.prepare('INSERT INTO clients (id, metadata, at) VALUES (?, ?, ?)').run(id, JSON.stringify(kept), Date.now());
    return { client_id: id, client_id_issued_at: Math.floor(Date.now() / 1000), ...kept,
             token_endpoint_auth_method: 'none', grant_types: ['authorization_code', 'refresh_token'], response_types: ['code'] };
  }
  async find(clientID) {
    // a client metadata document at this server's own URL (the Obsidian
    // plugin's): found without a request to itself
    const own = this.own().find((d) => d.client_id === clientID);
    if (own) return own;
    if (/^https:\/\//.test(clientID)) return this.#document(clientID);
    const row = this.database.prepare('SELECT metadata FROM clients WHERE id = ?').get(String(clientID));
    return row ? JSON.parse(row.metadata) : null;
  }
  async #document(url) {
    const kept = this.documents.get(url);
    if (kept && kept.until > Date.now()) return kept.metadata;
    const host = new URL(url).hostname;
    if (host === 'localhost' || /^(\d+\.){3}\d+$/.test(host) || host.includes(':')) return null;   // names only, never an address
    try {
      const response = await this.fetch(url, { signal: AbortSignal.timeout(5000), redirect: 'error', headers: { accept: 'application/json' } });
      if (!response.ok) return null;
      const metadata = await response.json();
      if (metadata.client_id !== url || !Array.isArray(metadata.redirect_uris) || !metadata.redirect_uris.every(okRedirect)) return null;
      this.documents.set(url, { metadata, until: Date.now() + 600_000 });
      return metadata;
    } catch { return null; }
  }
}

function okRedirect(uri) {
  try {
    const url = new URL(String(uri));
    return url.protocol === 'https:' || (url.protocol === 'http:' && ['localhost', '127.0.0.1', '[::1]'].includes(url.hostname));
  } catch { return false; }
}

async function body(request, limit = LIMIT) {
  const parts = [];
  let size = 0;
  for await (const chunk of request) {
    size += chunk.length;
    if (size > limit) throw Object.assign(new Error('too large'), { status: 413 });
    parts.push(chunk);
  }
  return Buffer.concat(parts).toString('utf8');
}

async function fields(request) {
  const text = await body(request);
  if ((request.headers['content-type'] ?? '').includes('application/json')) return text ? JSON.parse(text) : {};
  return Object.fromEntries(new URLSearchParams(text));
}

function send(response, status, value, headers = {}) {
  const json = typeof value === 'string' ? value : JSON.stringify(value);
  response.writeHead(status, { 'content-type': typeof value === 'string' ? 'text/html; charset=utf-8' : 'application/json',
                               'cache-control': 'no-store', ...headers });
  response.end(json);
}

const escape = (text) => String(text).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);

// The stand-in login: who you are, picked from the stand-in GitHub's users.
function loginPage(state, users) {
  const links = users.map((u) => `<li><a href="/login/choose?state=${encodeURIComponent(state)}&amp;login=${encodeURIComponent(u)}">${escape(u)}</a></li>`).join('');
  return `<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Sign in: tinyactors support</title>
<body style="font: 16px system-ui; max-width: 32rem; margin: 3rem auto; padding: 0 1rem">
<h1>Sign in (stand-in)</h1><p>This server has no GitHub App yet: pick who you are. Each is a user of the stand-in GitHub; bob maintains its tinyactors and tinyactors-napi.</p>
<ul>${links}</ul></body>`;
}

// The Obsidian plugin's OAuth client: its metadata document, at this
// server's /obsidian/client.json, is its client_id; GitHub sign-in ends on
// /obsidian/callback, which hands the code to obsidian://tinyactors-news.
export function obsidianClient(base) {
  return { client_id: `${base}/obsidian/client.json`, client_name: 'tinyactors news for Obsidian', client_uri: `${base}/obsidian/`,
           redirect_uris: [`${base}/obsidian/callback`], grant_types: ['authorization_code', 'refresh_token'],
           response_types: ['code'], token_endpoint_auth_method: 'none' };
}

// The callback page: the code and the state go on to Obsidian (a link to
// click where a browser blocks the redirect to another app).
function obsidianCallback(query) {
  const params = new URLSearchParams();
  for (const key of ['code', 'state', 'error', 'error_description']) if (query[key] !== undefined) params.set(key, String(query[key]));
  const target = `obsidian://tinyactors-news?${params}`;
  const said = query.error ? `Signing in did not work: ${escape(query.error_description ?? query.error)}. Obsidian will say so too.`
    : 'Opening Obsidian to finish signing in.';
  return `<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width"><meta name="referrer" content="no-referrer">
<title>Back to Obsidian</title><body style="font: 16px/1.5 system-ui; max-width: 32rem; margin: 3rem auto; padding: 0 1rem">
<h1>Back to Obsidian</h1><p>${said}</p><p><a id="open" href="${escape(target)}">Open Obsidian</a> if it does not open by itself.</p>
<script>location.href = document.getElementById('open').href; history.replaceState(null, '', location.pathname);</script></body>`;
}

// The install page and script, for a phone with no checkout: the files a
// vault needs (the plugin fetches the rest of its release itself on its
// first start), by name, and a script for a shell that can write into the
// vault's hidden .obsidian folder (a-Shell on an iPhone, Termux on Android).
const INSTALL_FILES = { plugin: ['main.js', 'manifest.json', 'styles.css'], rescue: ['main.js', 'manifest.json'] };
const INSTALL_FOLDERS = { plugin: 'tinyactors-news', rescue: 'tinyactors-news-rescue' };

function obsidianInstallScript(base) {
  const lines = ['#!/bin/sh', '# tinyactors news for Obsidian: run in your vault\'s folder (the one holding .obsidian).', 'set -e',
    '[ -d .obsidian ] || { echo "no .obsidian here: cd into your vault first"; exit 1; }'];
  for (const [kind, names] of Object.entries(INSTALL_FILES)) {
    const folder = `.obsidian/plugins/${INSTALL_FOLDERS[kind]}`;
    lines.push(`mkdir -p ${folder}`);
    for (const name of names) lines.push(`curl -fsSL -o ${folder}/${name} ${base}/obsidian/${kind}/${name}`);
  }
  lines.push('echo "installed: in Obsidian, Settings > Community plugins, turn on tinyactors news and tinyactors news rescue, then run Sign in"');
  return lines.join('\n') + '\n';
}

function obsidianInstallPage(base) {
  const links = Object.entries(INSTALL_FILES).map(([kind, names]) =>
    `<li><code>.obsidian/plugins/${INSTALL_FOLDERS[kind]}/</code>: ${names.map((n) => `<a href="${base}/obsidian/${kind}/${n}" download>${n}</a>`).join(', ')}</li>`).join('');
  return `<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>tinyactors news for Obsidian</title><body style="font: 16px/1.5 system-ui; max-width: 36rem; margin: 3rem auto; padding: 0 1rem">
<h1>tinyactors news for Obsidian</h1>
<p>Write tinyactors.dev's news as notes and publish them, signed in with GitHub. Put these files into your vault, then turn the two plugins on in <b>Settings &gt; Community plugins</b> and run <b>Sign in</b>. On its first start the plugin fetches the rest of its release and keeps itself up to date.</p>
<h2>iPhone and iPad</h2>
<p>The Files app hides <code>.obsidian</code>. Use <a href="https://apps.apple.com/app/a-shell/id1473805438">a-Shell</a>: run <code>pickFolder</code> and choose your vault's folder, then</p>
<pre style="white-space: pre-wrap">curl -fsSL ${base}/obsidian/install.sh | sh</pre>
<h2>Android</h2>
<p>Download <a href="${base}/obsidian/tinyactors-news.zip" download>tinyactors-news.zip</a> and unpack it into your vault's <code>.obsidian/plugins/</code> with a file manager: it holds the folders <code>tinyactors-news</code> and <code>tinyactors-news-rescue</code>. Or run the command above in Termux, from your vault's folder, or download the files one by one:</p>
<ul>${links}</ul>
<h2>A computer</h2>
<p>The same command, the zip, or <code>tinyactors-support/obsidian/install.sh &lt;vault&gt;</code> from a checkout.</p>
</body>`;
}

// A zip of files stored as they are (no compression: a few hundred KB of
// text), each entry {name, bytes}: the local headers, the central directory
// and its end record (APPNOTE.TXT 4.3), dated 1980-01-01 so the same files
// make the same bytes.
function storedZip(entries) {
  const locals = [], centrals = [];
  let offset = 0;
  for (const { name, bytes } of entries) {
    const path = Buffer.from(name, 'utf8'), sum = crc32(bytes);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0); local.writeUInt16LE(20, 4); local.writeUInt16LE(0x0800, 6);
    local.writeUInt16LE(0, 8); local.writeUInt16LE(0, 10); local.writeUInt16LE(0x21, 12);
    local.writeUInt32LE(sum, 14); local.writeUInt32LE(bytes.length, 18); local.writeUInt32LE(bytes.length, 22);
    local.writeUInt16LE(path.length, 26); local.writeUInt16LE(0, 28);
    const central = Buffer.alloc(46);
    central.writeUInt32LE(0x02014b50, 0); central.writeUInt16LE(20, 4); central.writeUInt16LE(20, 6); central.writeUInt16LE(0x0800, 8);
    central.writeUInt16LE(0, 10); central.writeUInt16LE(0, 12); central.writeUInt16LE(0x21, 14);
    central.writeUInt32LE(sum, 16); central.writeUInt32LE(bytes.length, 20); central.writeUInt32LE(bytes.length, 24);
    central.writeUInt16LE(path.length, 28); central.writeUInt32LE(offset, 42);
    locals.push(local, path, bytes); centrals.push(central, path);
    offset += local.length + path.length + bytes.length;
  }
  const directory = Buffer.concat(centrals), end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0); end.writeUInt16LE(entries.length, 8); end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(directory.length, 12); end.writeUInt32LE(offset, 16);
  return Buffer.concat([...locals, directory, end]);
}

const OBSIDIAN = new URL('../obsidian/dist/', import.meta.url);

// The bearer token of a request, or null.
const bearer = (request) => /^Bearer (.+)$/i.exec(request.headers.authorization ?? '')?.[1] ?? null;

export function serve({ support, gateway, port = 0, clientsPath = ':memory:', standinUsers = null, log = () => {}, pageSize = 100,
                        obsidian = OBSIDIAN }) {
  const clients = new Clients(clientsPath);
  const base = () => gateway.base;
  clients.own = () => [obsidianClient(base())];

  function mcpServer(caller) {
    const server = new Server({ name: 'tinyactors-support', version: VERSION },
      { capabilities: CAPABILITIES, instructions: INSTRUCTIONS });
    const { manifest } = gateway.content;
    server.setRequestHandler('tools/list', async () => ({
      tools: Object.entries(TOOLS).map(([name, t]) => ({ name, description: t.description, inputSchema: t.input,
                                                          outputSchema: t.output, ...(t.meta ? { _meta: t.meta } : {}) })) }));
    // A result is its structured content and a line of text; JSON only in
    // the structured content (lib/tools.mjs).
    server.setRequestHandler('tools/call', async (request) =>
      toolResult(gateway, caller, request.params.name, request.params.arguments));
    server.setRequestHandler('resources/list', async () => ({
      resources: [
        { uri: APP_URI, name: 'Issues', description: 'The issue list: filter, open, report, triage, close', mimeType: APP.mimeType },
        { uri: REPOSITORIES_URI, name: 'Repositories', description: 'The repository browser: repositories, their branches, a branch\'s commits arriving live',
          mimeType: REPOSITORIES_APP.mimeType },
        ...manifest.skills.flatMap((entry) => entry.resources.map((r) => resourceOf(manifest.files.get(r.uri), entry.frontmatter))),
      ] }));
    server.setRequestHandler('resources/read', async (request) => {
      if (request.params.uri === APP_URI)
        return { contents: [{ uri: APP_URI, mimeType: APP.mimeType, text: APP.html, _meta: APP.meta }] };
      if (request.params.uri === REPOSITORIES_URI)
        return { contents: [{ uri: REPOSITORIES_URI, mimeType: REPOSITORIES_APP.mimeType, text: REPOSITORIES_APP.html, _meta: REPOSITORIES_APP.meta }] };
      const file = manifest.files.get(request.params.uri);
      if (!file) throw new ResourceNotFoundError(request.params.uri);
      return { contents: [contentOf(file)] };
    });
    // The Skills extension: a complete manifest per skill, one skill by its
    // SKILL.md's URI, and a directory's direct children.
    server.setRequestHandler('skills/list', { params: params({ cursor: z.string().optional() }) }, async (request) => {
      const { items, nextCursor } = page(manifest.skills, request.cursor, pageSize);
      return { resultType: 'complete', skills: items, ...(nextCursor ? { nextCursor } : {}), ttlMs: TTL_MS, cacheScope: CACHE_SCOPE };
    });
    server.setRequestHandler('skills/get', { params: params({ uri: z.string() }) }, async (request) => {
      const skill = manifest.skills.find((entry) => entry.uri === request.uri);
      if (!skill) throw new ProtocolError(ProtocolErrorCode.InvalidParams, `not a skill this server serves: ${request.uri}`);
      return { resultType: 'complete', skill, ttlMs: TTL_MS, cacheScope: CACHE_SCOPE };
    });
    server.setRequestHandler('resources/directory/read', { params: params({ uri: z.string(), cursor: z.string().optional() }) },
      async (request) => {
        const children = manifest.directories.get(request.uri);
        if (!children) throw new ProtocolError(ProtocolErrorCode.InvalidParams, `not a directory this server serves: ${request.uri}`);
        const { items, nextCursor } = page(children, request.cursor, pageSize);
        return { resultType: 'complete', resources: items, ...(nextCursor ? { nextCursor } : {}), ttlMs: TTL_MS, cacheScope: CACHE_SCOPE };
      });
    return server;
  }

  // The 2026-07-28 revision (a request carries its revision in params._meta
  // and the MCP-Protocol-Version header; server/discover instead of
  // initialize): the SDK's per-request handler, answering JSON (an exchange
  // would turn into an event stream only for a notification sent before its
  // result, and no handler here sends one). The caller
  // rides in authInfo, which the handler passes through untouched.
  const modern = createMcpHandler(({ authInfo }) => mcpServer(authInfo?.extra?.caller ?? null),
    { legacy: 'reject', maxRequestBodySize: LIMIT });
  const modernNode = toNodeHandler(modern, { maxRequestBodySize: LIMIT });

  // /mcp and /: the token checked and the caller found here, before either
  // revision's handler, so a tool that needs a login is a 401 on both.
  async function mcp(request, response, resource) {
    if (request.method !== 'POST') return send(response, 405, { error: 'POST only: this server is stateless' }, { allow: 'POST' });
    const text = await body(request);
    let message;
    try { message = JSON.parse(text); } catch { return send(response, 400, { jsonrpc: '2.0', id: null, error: { code: -32700, message: 'not JSON' } }); }
    const token = /^Bearer (.+)$/i.exec(request.headers.authorization ?? '')?.[1];
    const calls = Array.isArray(message) ? message : [message];
    // The user's news since their last call goes out with a tool's result:
    // any other request (initialize, tools/list) only peeks, leaving it.
    const caller = token ? await gateway.caller(token, {
      peek: !calls.some((m) => m?.method === 'tools/call'),
      refresh: calls.some((m) => m?.method === 'tools/call' && m.params?.name === 'whoami') }) : null;
    const metadata = `Bearer resource_metadata="${metadataURL(resource)}"`;
    if (token && !caller) return send(response, 401, { error: 'invalid_token' }, { 'www-authenticate': `${metadata}, error="invalid_token"` });
    if (!caller && calls.some((m) => m?.method === 'tools/call' && gateway.needsCaller(m.params?.name)))
      return send(response, 401, { error: 'sign in to use this tool' }, { 'www-authenticate': metadata });
    if (!(await isLegacyRequest(await toWebRequest(request, message), message))) {
      request.auth = { token: token ?? '', clientId: '', scopes: [], extra: { caller } };
      return modernNode(request, response, message);
    }
    // The 2025 revisions (2025-11-25, 2025-06-18, ...: initialize, then
    // requests with no envelope): a server and a transport for this one
    // exchange, answering JSON.
    const server = mcpServer(caller);
    const transport = new NodeStreamableHTTPServerTransport({ sessionIdGenerator: undefined, enableJsonResponse: true });
    response.on('close', () => { transport.close(); server.close(); });
    await server.connect(transport);
    await transport.handleRequest(request, response, message);
  }

  // The protected resource is the address the client connected to: the
  // root, or /mcp. Its metadata is at the well-known path RFC 9728 (section
  // 3.1) forms from it, the resource's path after the well-known name, and
  // names that resource (section 3.3: identical to the one it was formed from).
  const resourceAt = (path) => (path === '/mcp' ? `${base()}/mcp` : base());
  const metadataURL = (resource) => `${base()}/.well-known/oauth-protected-resource${new URL(resource).pathname.replace(/\/$/, '')}`;
  // An MCP request at /: a POST, or a client's GET or DELETE (it asks for an
  // event stream, or sends JSON-RPC); a browser's GET is the page.
  const isMCP = (request) => request.method === 'POST' || /text\/event-stream/.test(request.headers.accept ?? '')
    || /application\/json/.test(request.headers['content-type'] ?? '');

  async function route(request, response) {
    const url = new URL(request.url, 'http://local');
    const path = url.pathname, query = Object.fromEntries(url.searchParams);
    if (path === '/mcp') return mcp(request, response, resourceAt('/mcp'));
    if (path === '/' && isMCP(request)) return mcp(request, response, resourceAt('/'));
    if (path === '/healthz') return send(response, 200, { ok: true, restored: support.restored });
    if (path === '/') return send(response, 200, `<!doctype html><meta charset="utf-8"><title>tinyactors support</title>
<p>The support channel of tinyactors for agents: connect an MCP client to <code>${escape(base())}/mcp</code>.</p>`);
    if (path === '/.well-known/oauth-protected-resource' || path === '/.well-known/oauth-protected-resource/mcp')
      return send(response, 200, { resource: resourceAt(path.slice('/.well-known/oauth-protected-resource'.length)),
                                   authorization_servers: [base()], bearer_methods_supported: ['header'], resource_name: 'tinyactors support' });
    if (path === '/.well-known/oauth-authorization-server' || path === '/.well-known/openid-configuration')
      return send(response, 200, {
        issuer: base(), authorization_endpoint: `${base()}/authorize`, token_endpoint: `${base()}/token`,
        registration_endpoint: `${base()}/register`, response_types_supported: ['code'],
        grant_types_supported: ['authorization_code', 'refresh_token'], code_challenge_methods_supported: ['S256'],
        token_endpoint_auth_methods_supported: ['none'], client_id_metadata_document_supported: true });
    if (path === '/register' && request.method === 'POST') {
      const registered = clients.register(await fields(request));
      return registered ? send(response, 201, registered) : send(response, 400, { error: 'invalid_redirect_uri' });
    }
    if (path === '/authorize') {
      if (query.response_type !== 'code' || query.code_challenge_method !== 'S256' || !query.code_challenge)
        return send(response, 400, { error: 'invalid_request', error_description: 'response_type=code and PKCE with S256' });
      const client = await clients.find(query.client_id ?? '');
      if (!client) return send(response, 400, { error: 'invalid_client' });
      if (!client.redirect_uris.includes(query.redirect_uri)) return send(response, 400, { error: 'invalid_redirect_uri' });
      const started = await gateway.authorize({ clientID: query.client_id, redirectURI: query.redirect_uri,
        challenge: query.code_challenge, clientState: query.state, resource: query.resource });
      return started.status === 302 ? send(response, 302, '', { location: started.location }) : send(response, started.status, { error: started.error });
    }
    if (path === '/login' && standinUsers) return send(response, 200, loginPage(query.state ?? '', standinUsers));
    if (path === '/login/choose' && standinUsers) {
      if (!standinUsers.includes(query.login)) return send(response, 400, { error: 'no such user' });
      return send(response, 302, '', { location: `${base()}/github/callback?state=${encodeURIComponent(query.state ?? '')}&code=code-${encodeURIComponent(query.login)}` });
    }
    if (path === '/github/callback') {
      const back = await gateway.githubCallback({ state: query.state, code: query.code });
      return back.status === 302 ? send(response, 302, '', { location: back.location }) : send(response, back.status, { error: back.error });
    }
    if (path === '/token' && request.method === 'POST') {
      const form = await fields(request);
      const answer = form.grant_type === 'authorization_code'
        ? await gateway.token({ code: form.code, verifier: form.code_verifier, redirectURI: form.redirect_uri })
        : form.grant_type === 'refresh_token' ? await gateway.refresh({ refreshToken: form.refresh_token })
        : { status: 400, error: 'unsupported_grant_type' };
      const { status, ...rest } = answer;
      return send(response, status, rest);
    }
    const upload = /^\/uploads\/([0-9.]+)$/.exec(path);
    if (upload && request.method === 'PUT') {
      const { status, ...rest } = await gateway.upload({ uploadID: upload[1], query, chunks: request });
      if (!request.readableEnded) request.resume();   // a refusal before the body: drain it, so the client reads the answer
      return send(response, status, rest);
    }
    const file = /^\/files\/(.+)$/.exec(path);
    if (file && request.method === 'GET') {
      const key = file[1].split('/').map(decodeURIComponent).join('/');
      const bytes = gateway.blobs.verify(key, query.expires, query.signature) && gateway.blobs.get(key);
      if (!bytes) return send(response, 404, { error: 'no such file, or the link expired' });
      response.writeHead(200, { 'content-type': 'application/octet-stream', 'x-content-type-options': 'nosniff',
        'content-disposition': `attachment; filename="${key.split('/').pop().replace(/[^A-Za-z0-9._-]/g, '_')}"`,
        'content-security-policy': "default-src 'none'", 'cache-control': 'private, no-store' });
      return response.end(bytes);
    }
    if (path.startsWith('/api/news')) return news(request, response, path, query);
    if (path === '/obsidian') { response.writeHead(301, { location: '/obsidian/' }); return response.end(); }
    if (path.startsWith('/obsidian/')) return plugin(request, response, path, query);
    return send(response, 404, { error: 'not found' });
  }

  // The news API: the same operations as the news tools, answered as JSON
  // with their HTTP status (lib/gateway.mjs, "the news").
  async function news(request, response, path, query) {
    const token = bearer(request);
    const caller = token ? await gateway.caller(token) : null;
    if (token && !caller) return send(response, 401, { error: 'invalid_token' }, { 'www-authenticate': 'Bearer error="invalid_token"' });
    const answer = ({ status, result }) => send(response, status, result);
    const m = /^\/api\/news(?:\/([^/]+)(?:\/(publish|preview|images\/([^/]+)))?)?\/?$/.exec(path);
    if (!m) return send(response, 404, { error: 'not found' });
    const slug = m[1] && decodeURIComponent(m[1]), what = m[2], method = request.method;
    const signIn = () => send(response, 401, { error: 'sign in: a bearer token of this server' }, { 'www-authenticate': `Bearer resource_metadata="${metadataURL(resourceAt('/'))}"` });
    if (!slug) return method === 'GET' ? answer(await gateway.listNews(caller)) : send(response, 405, { error: 'GET only' }, { allow: 'GET' });
    if (!what) {
      if (method === 'GET') return answer(await gateway.getNews(slug, caller));
      if (method === 'PUT') { if (!caller) return signIn(); return answer(await gateway.saveNews(slug, await body(request), caller)); }
      if (method === 'DELETE') { if (!caller) return signIn(); return answer(await gateway.unpublishNews(slug, caller)); }
      return send(response, 405, { error: 'GET, PUT or DELETE' }, { allow: 'GET, PUT, DELETE' });
    }
    if (what === 'preview') return method === 'GET' ? answer(await gateway.previewNews(slug, caller)) : send(response, 405, { error: 'GET only' }, { allow: 'GET' });
    if (what === 'publish') {
      if (method !== 'POST') return send(response, 405, { error: 'POST only' }, { allow: 'POST' });
      if (!caller) return signIn();
      let revision;
      try { revision = (await fields(request)).revision; } catch { return send(response, 400, { error: 'not JSON' }); }
      return answer(await gateway.publishNews(slug, String(revision ?? ''), caller));
    }
    const image = decodeURIComponent(m[3]);
    // an image's slot (as upload_news_image), and its bytes, whole or in pieces
    if (method === 'POST') {
      if (!caller) return signIn();
      let declared;
      try { declared = await fields(request); } catch { return send(response, 400, { error: 'not JSON' }); }
      return answer(await gateway.newsImageSlot({ ...declared, slug, name: image }, caller));
    }
    if (method !== 'PUT') return send(response, 405, { error: 'POST or PUT' }, { allow: 'POST, PUT' });
    if (!caller && !query.signature) return signIn();
    const done = await gateway.newsImage({ slug, name: image, query, contentType: request.headers['content-type'], chunks: request, caller });
    if (!request.readableEnded) request.resume();
    return answer(done);
  }

  // The Obsidian plugin: its OAuth client document and callback, and its
  // releases (obsidian/dist/, built by the deploy): latest.json and each
  // file by its SHA-256.
  function plugin(request, response, path, query) {
    if (path === '/obsidian/client.json') return send(response, 200, obsidianClient(base()), { 'cache-control': 'public, max-age=300' });
    if (path === '/obsidian/callback') return send(response, 200, obsidianCallback(query));
    if (path === '/obsidian/') return send(response, 200, obsidianInstallPage(base()));
    if (path === '/obsidian/install.sh') {
      response.writeHead(200, { 'content-type': 'text/plain; charset=utf-8', 'cache-control': 'no-cache' });
      return response.end(obsidianInstallScript(base()));
    }
    if (path === '/obsidian/tinyactors-news.zip') return installZip(response);
    const named = /^\/obsidian\/(plugin|rescue)\/([a-z.]+)$/.exec(path);
    if (named) return installFile(response, named[1], named[2]);
    const file = path === '/obsidian/latest.json' ? 'latest.json' : /^\/obsidian\/files\/([0-9a-f]{64})$/.exec(path)?.[1];
    if (!file) return send(response, 404, { error: 'not found' });
    const at = new URL(file === 'latest.json' ? file : `files/${file}`, obsidian);
    if (!existsSync(at)) return send(response, 404, { error: 'no plugin release on this server' });
    response.writeHead(200, { 'content-type': file === 'latest.json' ? 'application/json' : 'application/octet-stream',
      'x-content-type-options': 'nosniff', 'cache-control': file === 'latest.json' ? 'no-cache' : 'public, max-age=31536000, immutable' });
    return response.end(readFileSync(at));
  }

  // A file of the latest release by its name (the plugin's, through
  // latest.json's hashes; the rescue's, from its build), for a download.
  function installBytes(kind, name) {
    if (!INSTALL_FILES[kind].includes(name)) return null;
    let at;
    if (kind === 'plugin') {
      const latest = new URL('latest.json', obsidian);
      const hash = existsSync(latest) ? JSON.parse(readFileSync(latest, 'utf8')).files?.[name]?.sha256 : null;
      at = hash && /^[0-9a-f]{64}$/.test(hash) ? new URL(`files/${hash}`, obsidian) : null;
    } else at = new URL(`rescue/${name}`, obsidian);
    return at && existsSync(at) ? readFileSync(at) : null;
  }

  function download(response, filename, bytes, type = 'application/octet-stream') {
    response.writeHead(200, { 'content-type': type, 'content-disposition': `attachment; filename="${filename}"`,
      'x-content-type-options': 'nosniff', 'cache-control': 'no-cache' });
    return response.end(bytes);
  }

  function installFile(response, kind, name) {
    if (!INSTALL_FILES[kind].includes(name)) return send(response, 404, { error: 'not found' });
    const bytes = installBytes(kind, name);
    return bytes ? download(response, name, bytes) : send(response, 404, { error: 'no plugin release on this server' });
  }

  // Both plugins' folders in one zip, to unpack into .obsidian/plugins/.
  function installZip(response) {
    const entries = [];
    for (const [kind, names] of Object.entries(INSTALL_FILES))
      for (const name of names) {
        const bytes = installBytes(kind, name);
        if (!bytes) return send(response, 404, { error: 'no plugin release on this server' });
        entries.push({ name: `${INSTALL_FOLDERS[kind]}/${name}`, bytes });
      }
    return download(response, 'tinyactors-news.zip', storedZip(entries), 'application/zip');
  }

  // Each step of an OAuth client's connection, logged, so a client that stops
  // can be followed: discovery, registration, authorize, the GitHub callback,
  // the token, and refusals of /mcp. Never a secret: no code, verifier, state
  // or token; for authorize, only the client, the redirect URI, the resource,
  // the scope and whether PKCE came.
  const followed = /^\/(\.well-known\/|register$|authorize$|github\/callback$|token$|$)/;
  function trace(request, response) {
    const url = new URL(request.url, 'http://local');
    const path = url.pathname;
    if (!followed.test(path) && !(path === '/mcp' && response.statusCode >= 400)) return;
    if (path === '/' && isMCP(request) && response.statusCode < 400) return;   // MCP at the root, answered: not a step of the login
    const q = url.searchParams;
    const fields = path === '/authorize'
      ? ` client_id=${q.get('client_id')} redirect_uri=${q.get('redirect_uri')} resource=${q.get('resource')} scope=${q.get('scope')} pkce=${q.get('code_challenge_method')}`
      : '';
    log(`oauth: ${request.method} ${path} -> ${response.statusCode}${fields} (${String(request.headers['user-agent'] ?? '').slice(0, 80)})`);
  }

  const server = createServer((request, response) => {
    response.on('finish', () => trace(request, response));
    // the caller's trace, for the asks the request makes (lib/host.mjs)
    const traceparent = typeof request.headers.traceparent === 'string' ? request.headers.traceparent : undefined;
    requestTrace.run(traceparent, () => route(request, response)).catch((error) => {
      log(`${request.method} ${request.url}: ${error.stack ?? error}`);
      if (!response.headersSent) send(response, error.status ?? 500, { error: error.status ? error.message : 'internal error' });
      else response.end();
    });
  });
  return new Promise((resolve) => server.listen(port, () => resolve(server)));
}
