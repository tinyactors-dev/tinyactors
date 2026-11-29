// MCP at both addresses, /mcp and the root, on each protocol revision a
// client speaks: 2026-07-28 (server/discover, the per-request _meta
// envelope, the MCP-Protocol-Version and Mcp-Method headers) and the 2025
// revisions (initialize, then requests with no envelope). For each: the
// discovery, tools/list with every output schema, a tool call, the 401
// that starts a login (naming the metadata of the resource the client
// connected to, RFC 9728), skills/list, and a signed-in call; then the
// OAuth flow for each resource, a token for either working at both.

import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { after, before, describe, it } from 'node:test';
import { serve } from '../lib/http.mjs';
import { TOOLS } from '../lib/tools.mjs';
import { MODERN, REVISIONS, rpcAt, stack } from './stack.mjs';

describe('MCP at /mcp and at the root, on every revision', () => {
  let s, server, base, token;
  const redirectURI = 'https://chatgpt.com/connector_platform_oauth_redirect';

  before(async () => {
    s = await stack();
    server = await serve({ support: s.support, gateway: s.gateway, standinUsers: ['ann', 'bob'] });
    base = `http://127.0.0.1:${server.address().port}`;
    s.gateway.base = base;
    s.blobs.base = base;
  });
  after(async () => { server.close(); await s.support.close(); });

  const urlOf = (path) => (path === '/' ? `${base}/` : `${base}${path}`);
  const resourceOf = (path) => (path === '/' ? base : `${base}/mcp`);
  const metadataOf = (path) => `${base}/.well-known/oauth-protected-resource${path === '/' ? '' : '/mcp'}`;

  // A person signed in through the stand-in login, for the given resource.
  async function signIn(resource, login = 'ann') {
    const registered = await (await fetch(`${base}/register`, { method: 'POST', headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ client_name: 'Codex', redirect_uris: [redirectURI] }) })).json();
    const verifier = 'a-verifier-of-enough-length-0123456789abcdefghijklmnop';
    const query = new URLSearchParams({ response_type: 'code', client_id: registered.client_id, redirect_uri: redirectURI,
      code_challenge: createHash('sha256').update(verifier).digest('base64url'), code_challenge_method: 'S256',
      state: 'client-state', resource });
    const toLogin = await fetch(`${base}/authorize?${query}`, { redirect: 'manual' });
    assert.equal(toLogin.status, 302, `authorize for ${resource}`);
    const state = new URL(toLogin.headers.get('location')).searchParams.get('state');
    const chosen = await fetch(`${base}/login/choose?state=${state}&login=${login}`, { redirect: 'manual' });
    const back = new URL((await fetch(chosen.headers.get('location'), { redirect: 'manual' })).headers.get('location'));
    assert.equal(back.searchParams.get('state'), 'client-state');
    const issued = await fetch(`${base}/token`, { method: 'POST', headers: { 'content-type': 'application/x-www-form-urlencoded' },
      body: new URLSearchParams({ grant_type: 'authorization_code', code: back.searchParams.get('code'), code_verifier: verifier,
                                  redirect_uri: redirectURI }) });
    assert.equal(issued.status, 200);
    await s.idle();
    return (await issued.json()).access_token;
  }

  it('describes each resource at its own well-known path, and refuses a resource that is not this server', async () => {
    for (const path of ['/', '/mcp']) {
      const metadata = await (await fetch(metadataOf(path))).json();
      assert.equal(metadata.resource, resourceOf(path), path);
      assert.deepEqual(metadata.authorization_servers, [base]);
    }
    for (const resource of [base, `${base}/`, `${base}/mcp`]) await signIn(resource);
    const query = new URLSearchParams({ response_type: 'code', client_id: 'https://client.invalid/client.json', redirect_uri: redirectURI,
      code_challenge: 'x', code_challenge_method: 'S256', resource: 'https://elsewhere.example/mcp' });
    const registered = await (await fetch(`${base}/register`, { method: 'POST', headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ redirect_uris: [redirectURI] }) })).json();
    query.set('client_id', registered.client_id);
    const refused = await fetch(`${base}/authorize?${query}`, { redirect: 'manual' });
    assert.equal(refused.status, 400);
    assert.equal((await refused.json()).error, 'invalid_target');
  });

  it('keeps the page for a browser at the root; a GET from an MCP client is refused as at /mcp', async () => {
    const page = await fetch(`${base}/`, { headers: { accept: 'text/html' } });
    assert.equal(page.status, 200);
    assert.match(page.headers.get('content-type'), /text\/html/);
    assert.match(await page.text(), /connect an MCP client/);
    for (const path of ['/', '/mcp'])
      assert.equal((await fetch(urlOf(path), { headers: { accept: 'text/event-stream' } })).status, 405, path);
  });

  it('a token for either resource works at both addresses', async () => {
    const atRoot = await signIn(base, 'bob'), atMCP = await signIn(`${base}/mcp`, 'bob');
    for (const issued of [atRoot, atMCP]) for (const path of ['/', '/mcp']) {
      const { body } = await rpcAt(urlOf(path), { revision: MODERN, method: 'tools/call', params: { name: 'whoami', arguments: {} }, token: issued });
      assert.equal(body.result.structuredContent.login, 'bob', path);
    }
    token = atMCP;
  });

  let reference;   // what the oldest revision at /mcp answers: what every other revision and address must answer too
  for (const revision of [...REVISIONS].reverse()) for (const path of ['/mcp', '/']) {
    it(`${revision} at ${path}: discovery, tools, a call, the login, skills`, async () => {
      const url = urlOf(path);
      const rpc = (method, params, bearer) => rpcAt(url, { revision, method, params, token: bearer });

      // discovery: server/discover, or initialize
      const found = revision === MODERN ? await rpc('server/discover', {})
        : await rpc('initialize', { protocolVersion: revision, capabilities: {}, clientInfo: { name: 'test', version: '1' } });
      assert.equal(found.status, 200, JSON.stringify(found.body));
      const { result } = found.body;
      if (revision === MODERN) {
        assert.ok(result.supportedVersions.includes(MODERN));
        assert.equal(result._meta['io.modelcontextprotocol/serverInfo'].name, 'tinyactors-support');
      } else {
        assert.equal(result.protocolVersion, revision, 'the revision the client asked for');
        assert.equal(result.serverInfo.name, 'tinyactors-support');
      }
      assert.deepEqual(result.capabilities.extensions, { 'io.modelcontextprotocol/skills': { directoryRead: true } });
      assert.match(result.instructions, /known_issues first/);

      // tools/list: every tool, its output schema an object
      const { tools } = (await rpc('tools/list', {})).body.result;
      assert.deepEqual(tools.map((t) => t.name), Object.keys(TOOLS));
      for (const tool of tools) {
        assert.equal(tool.outputSchema.type, 'object', tool.name);
        assert.deepEqual(tool.outputSchema, TOOLS[tool.name].output, `${tool.name}: the output schema as declared`);
        assert.deepEqual(tool.inputSchema, TOOLS[tool.name].input, `${tool.name}: the input schema as declared`);
      }

      // a tool for anyone
      const call = (await rpc('tools/call', { name: 'known_issues', arguments: {} })).body.result;
      assert.deepEqual(call.structuredContent, { issues: [] });
      assert.deepEqual(call.content, [{ type: 'text', text: 'No such issues.' }]);

      // a tool that needs a login: 401, naming this resource's metadata
      const refused = await rpc('tools/call', { name: 'report_issue', arguments: { repo: 'tinyactors-dev/tinyactors', component: 'docs', title: 'x' } });
      assert.equal(refused.status, 401);
      assert.equal(refused.headers.get('www-authenticate'), `Bearer resource_metadata="${metadataOf(path)}"`);
      assert.equal((await (await fetch(metadataOf(path))).json()).resource, resourceOf(path), 'the metadata names the address connected to');
      const forged = await rpc('tools/list', {}, '0123456789ab.forged');
      assert.equal(forged.status, 401);
      assert.equal(forged.headers.get('www-authenticate'), `Bearer resource_metadata="${metadataOf(path)}", error="invalid_token"`);

      // skills/list
      const listed = (await rpc('skills/list', {})).body.result;
      assert.equal(listed.resultType, 'complete');
      assert.ok(listed.skills.some((k) => k.uri === 'skill://using-tinyactors/SKILL.md'));

      // signed in
      const whoami = (await rpc('tools/call', { name: 'whoami', arguments: {} }, token)).body.result;
      assert.equal(whoami.structuredContent.login, 'bob');

      // the same tools, results and skills everywhere
      const seen = { tools, call: { content: call.content, structuredContent: call.structuredContent }, skills: listed.skills };
      if (reference) assert.deepEqual(seen, reference, 'the same as the oldest revision at /mcp');
      else reference = seen;
    });
  }
});
