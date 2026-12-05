// The whole service in one process, on a SimulatedClock, with the
// stand-ins: what the tests drive. Each call to stack() is its own.

import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { crc32 } from 'node:zlib';
import { SimulatedClock } from '@tinyactors/node';
import { Support } from '../lib/host.mjs';
import { Gateway } from '../lib/gateway.mjs';
import { Browser } from '../lib/browse.mjs';
import { Content } from '../lib/content.mjs';
import { MemoryBlobs } from '../lib/processors/blobs.mjs';
import { Catalog } from '../lib/processors/catalog.mjs';
import { Scanner } from '../lib/processors/scan.mjs';
import { FakeGitHub, FakeJev, FakeSite } from '../lib/processors/standins.mjs';
import { AjvJsonSchemaValidator } from '@modelcontextprotocol/server/validators/ajv';
import { TOOLS, summarize } from '../lib/tools.mjs';

// Every tool result a test sees is checked as a client would: its structured
// content against the tool's output schema (with the SDK's own validator,
// the one its client uses), and its text: short, never JSON.
const validator = new AjvJsonSchemaValidator();
const schemas = Object.fromEntries(Object.entries(TOOLS).map(([name, t]) => [name, validator.getValidator(t.output)]));
export const seen = {};   // tool -> the answers it gave: what the tests reached
export function checked(name, structured) {
  if (!schemas[name]) {   // no such tool: an error, said in a line
    assert.ok(structured.error && !/[{[]/.test(summarize(name, structured)), `${name}: ${JSON.stringify(structured)}`);
    (seen.unknown ??= new Set()).add('error');
    return summarize(name, structured);
  }
  const verdict = schemas[name](structured);
  assert.ok(verdict.valid, `${name}: ${verdict.errorMessage}\n${JSON.stringify(structured)}`);
  const text = summarize(name, structured);
  // A document (a skill's file, a guide) is its own text, code samples and all: neither short nor free of
  // braces. Every other tool's text is a line or two, and its JSON is in the structured content only.
  if (!(['get_skill', 'get_doc'].includes(name) && !structured.answer)) {
    assert.ok(!/^\s*[[{]/.test(text) && !/"\w+"\s*:/.test(text), `${name}: JSON in the text: ${text}`);
    assert.ok(text.split('\n').length <= 12 && text.length <= 2000, `${name}: the text is long: ${text}`);
  }
  (seen[name] ??= new Set()).add(structured.error ? 'error' : structured.answer ?? 'ok');
  return text;
}

export const BASE = 'https://support.test';
const CLI = new URL('../../tinyactors-core/build/dev/bin/tinyactors', import.meta.url).pathname;

export function sha(bytes) { return createHash('sha256').update(bytes).digest('hex'); }

export async function stack({ data = mkdtempSync(join(tmpdir(), 'support-')), resident = 6, shared = null, rebuild = false } = {}) {
  const parts = shared ?? {
    github: new FakeGitHub(), jev: new FakeJev(), catalog: new Catalog(),
    blobs: new MemoryBlobs({ secret: 'test', base: BASE }),
  };
  parts.scanner ??= new Scanner(parts.blobs, existsSync(CLI) ? CLI : undefined);
  parts.site ??= new FakeSite();
  const clock = new SimulatedClock(), ended = [], faults = [];
  const support = new Support({
    data, clock, resident, snapshotDelay: 1e9, rebuild,
    log: (line) => { if (/faulted|failed/.test(line)) faults.push(line); },
    processors: { github: parts.github.processor, catalog: parts.catalog.processor, decide: parts.jev.processor,
                  blobs: parts.blobs.processor, scan: parts.scanner.processor, site: parts.site.processor },
  });
  parts.catalog.now = () => support.wallNow();   // the catalog's times on the simulated clock
  parts.blobs.now = () => support.wallNow();     // and the links' expiries
  support.upgrade();
  support.onDone = (_actor, donedata) => ended.push(donedata);
  const content = new Content({ skills: new URL('../skills/', import.meta.url).pathname,
                                docs: [{ directory: new URL('./fixtures/docs/', import.meta.url).pathname, prefix: 'docs' }] });
  // the browser's answers are kept for no time: a test sees GitHub as it is now (test/browse.test.mjs keeps them)
  const browse = new Browser({ github: parts.github.processor, ttl: { repos: 0, branches: 0, commits: 0 } });
  const gateway = new Gateway({ support, base: BASE, blobs: parts.blobs, content, catalog: parts.catalog, browse });
  const idle = () => support.host.idle();
  await idle();

  async function advance(ms) { clock.increment(ms); await idle(); }

  // A tool call as the MCP layer makes it: the caller from the token.
  async function tool(token, name, args = {}) {
    const caller = token ? await gateway.caller(token, { refresh: name === 'whoami' }) : null;
    const answer = await gateway.callTool(name, args, caller);
    await idle();
    checked(name, answer.error ? { error: answer.error } : answer.result);
    return answer.result ?? answer;
  }

  // An MCP client signing a person in: PKCE, the stand-in GitHub, the code for tokens.
  async function signIn(githubCode) {
    const verifier = `verifier-for-${githubCode}-0123456789abcdefghijklmnopqrstuvwxyz`;
    const client = { clientID: 'claude-ai', redirectURI: 'https://claude.ai/api/mcp/auth_callback', clientState: 'xyz' };
    const started = await gateway.authorize({ ...client, challenge: createHash('sha256').update(verifier).digest('base64url'),
                                              resource: `${BASE}/mcp` });
    assert.equal(started.status, 302);
    const state = new URL(started.location).searchParams.get('state');
    const back = await gateway.githubCallback({ state, code: githubCode });
    assert.equal(back.status, 302, JSON.stringify(back));
    const tokens = await gateway.token({ code: back.code, verifier, redirectURI: client.redirectURI });
    assert.equal(tokens.status, 200, JSON.stringify(tokens));
    await idle();
    return tokens;
  }

  // An agent attaching a file: the slot by MCP, then the bytes by PUT to
  // its signed link, as curl -T sends them (no token). `lie` declares
  // another size or sha256.
  async function attach(token, id, name, type, bytes, lie = {}) {
    const slot = await tool(token, 'attach_file', { id, name, type, size: lie.size ?? bytes.length, sha256: lie.sha256 ?? sha(bytes) });
    if (slot.answer !== 'upload.opened') return { slot };
    const put = await putTo(slot.uploadURL, bytes);
    return { slot, put };
  }

  // A PUT of `bytes` to an upload link, as the server routes it.
  async function putTo(url, bytes) {
    const link = new URL(url);
    const uploadID = /^\/uploads\/([0-9.]+)$/.exec(link.pathname)?.[1];
    const put = await gateway.upload({ uploadID, query: Object.fromEntries(link.searchParams),
                                       chunks: [bytes.subarray(0, 8), bytes.subarray(8)] });
    await idle();
    return put;
  }

  return { ...parts, clock, support, gateway, content, ended, faults, data, idle, advance, tool, signIn, attach, putTo };
}

// A zip of stored entries (local headers only, which is what the scan
// reads); `claim` writes another uncompressed size into the headers.
export function zip(entries, { claim } = {}) {
  return Buffer.concat(entries.map(([name, text]) => {
    const data = Buffer.from(text), header = Buffer.alloc(30), file = Buffer.from(name);
    header.writeUInt32LE(0x04034b50, 0); header.writeUInt16LE(20, 4);
    header.writeUInt32LE(crc32(data), 14); header.writeUInt32LE(data.length, 18);
    header.writeUInt32LE(claim ?? data.length, 22); header.writeUInt16LE(file.length, 26);
    return Buffer.concat([header, file, data]);
  }));
}

// The protocol revisions the server serves, and how a client of each sends
// a request over Streamable HTTP: a 2025 client initializes, then sends
// MCP-Protocol-Version on each later request; a 2026-07-28 client puts its
// revision, info and capabilities in every request's params._meta and sends
// the MCP-Protocol-Version, Mcp-Method and (for a call or a read) Mcp-Name
// headers (SEP-2243).
export const REVISIONS = ['2026-07-28', '2025-11-25', '2025-06-18'];
export const MODERN = '2026-07-28';
const ENVELOPE = (revision) => ({ 'io.modelcontextprotocol/protocolVersion': revision,
  'io.modelcontextprotocol/clientInfo': { name: 'test', version: '1' }, 'io.modelcontextprotocol/clientCapabilities': {} });
const NAMED = { 'tools/call': 'name', 'resources/read': 'uri' };
let requestID = 0;
export async function rpcAt(url, { revision = '2025-11-25', method, params, token, envelope = revision >= MODERN }) {
  const modern = revision >= MODERN && envelope;
  const headers = { 'content-type': 'application/json', accept: 'application/json, text/event-stream',
    ...(token ? { authorization: `Bearer ${token}` } : {}),
    ...(method !== 'initialize' ? { 'mcp-protocol-version': revision } : {}),
    ...(modern ? { 'mcp-method': method, ...(NAMED[method] ? { 'mcp-name': params[NAMED[method]] } : {}) } : {}) };
  const sent = modern ? { ...params, _meta: { ...ENVELOPE(revision), ...params?._meta } } : params;
  const response = await fetch(url, { method: 'POST', headers,
    body: JSON.stringify({ jsonrpc: '2.0', id: ++requestID, method, ...(sent ? { params: sent } : {}) }) });
  const text = await response.text();
  return { status: response.status, headers: response.headers, body: text ? JSON.parse(text) : null };
}
