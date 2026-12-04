// The news over HTTP (/api/news, as the Obsidian plugin calls it) and the
// plugin's own paths: its OAuth client document, which the server accepts
// without fetching itself, its callback, and its releases.

import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdtempSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { after, before, describe, it } from 'node:test';
import { serve } from '../lib/http.mjs';
import { stack, sha } from './stack.mjs';

const NOTE = readFileSync(new URL('./fixtures/news/hibernating-carts.md', import.meta.url), 'utf8');
const SLUG = 'hibernating-carts';
const png = (text) => Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), Buffer.from(text)]);

describe('the news over HTTP, and the Obsidian plugin\'s paths', () => {
  let s, server, base, bob, ann, plugin;

  before(async () => {
    s = await stack();
    bob = (await s.signIn('code-bob')).access_token;
    ann = (await s.signIn('code-ann')).access_token;
    plugin = mkdtempSync(join(tmpdir(), 'plugin-'));
    mkdirSync(join(plugin, 'files'));
    writeFileSync(join(plugin, 'latest.json'), JSON.stringify({ version: 'v1', files: { 'main.js': { sha256: sha('main.js bytes') } } }));
    mkdirSync(join(plugin, 'rescue'));
    writeFileSync(join(plugin, 'rescue', 'main.js'), 'rescue bytes');
    writeFileSync(join(plugin, 'files', sha('main.js bytes')), 'main.js bytes');
    server = await serve({ support: s.support, gateway: s.gateway, standinUsers: ['ann', 'bob'], obsidian: pathToFileURL(`${plugin}/`) });
    base = `http://127.0.0.1:${server.address().port}`;
    s.gateway.base = base;
  });
  after(async () => { server.close(); await s.support.close(); });

  const api = async (method, path, { token, body, type } = {}) => {
    const response = await fetch(`${base}${path}`, { method, body,
      headers: { ...(token ? { authorization: `Bearer ${token}` } : {}), ...(type ? { 'content-type': type } : {}) } });
    const text = await response.text();
    return { status: response.status, value: text ? JSON.parse(text) : null };
  };

  it('saves, uploads, previews, publishes and unpublishes a post', async () => {
    assert.equal((await api('PUT', `/api/news/${SLUG}`, { body: NOTE })).status, 401);
    assert.equal((await api('PUT', `/api/news/${SLUG}`, { token: ann, body: NOTE })).status, 403);
    let r = await api('PUT', `/api/news/${SLUG}`, { token: bob, body: NOTE, type: 'text/markdown' });
    assert.equal(r.status, 200);
    assert.equal(r.value.answer, 'saved');
    // an image by the token: its type from the request, checked against its bytes
    r = await api('PUT', `/api/news/${SLUG}/images/cart-states.png`, { token: bob, body: Buffer.from('GIF89a not a png'), type: 'image/png' });
    assert.equal(r.status, 422);
    assert.match(r.value.reason, /not image\/png/);
    for (const name of ['cart-states.png', 'memory-by-population.png']) {
      r = await api('PUT', `/api/news/${SLUG}/images/${name}`, { token: bob, body: png(name), type: 'image/png' });
      assert.equal(r.status, 200, JSON.stringify(r.value));
    }
    // the same bytes again: the same revision
    const again = await api('PUT', `/api/news/${SLUG}/images/cart-states.png`, { token: bob, body: png('cart-states.png'), type: 'image/png' });
    assert.equal(again.value.revision, r.value.revision);
    assert.equal(again.value.images.length, 2);
    assert.equal(again.value.images[0].key, undefined, 'no blob key leaves the server');
    const preview = await api('GET', `/api/news/${SLUG}/preview`, { token: bob });
    assert.equal(preview.value.ok, true);
    assert.equal((await api('GET', `/api/news/${SLUG}/preview`)).status, 404, 'a draft is a maintainer\'s');
    r = await api('POST', `/api/news/${SLUG}/publish`, { token: bob, body: JSON.stringify({ revision: again.value.revision }), type: 'application/json' });
    assert.equal(r.status, 202);
    assert.equal(r.value.answer, 'publishing');
    await s.idle();
    const list = await api('GET', '/api/news');
    assert.deepEqual(list.value.posts.map((p) => [p.slug, p.state]), [[SLUG, 'published']]);
    assert.equal((await api('GET', `/api/news/${SLUG}`)).value.markdown, undefined);
    assert.equal((await api('GET', `/api/news/${SLUG}`, { token: bob })).value.markdown, NOTE);
    r = await api('POST', `/api/news/${SLUG}/publish`, { token: bob, body: JSON.stringify({ revision: again.value.revision }), type: 'application/json' });
    assert.equal(r.value.answer, 'already.published');
    assert.equal((await api('DELETE', `/api/news/${SLUG}`, { token: bob })).status, 202);
    await s.idle();
    assert.equal((await api('GET', `/api/news/${SLUG}`, { token: bob })).value.state, 'draft');
    assert.equal((await api('POST', '/api/news/nothing/publish', { token: bob, body: '{}', type: 'application/json' })).status, 404);
  });

  it('serves the plugin\'s client document and accepts it at /authorize without fetching it', async () => {
    const client = await (await fetch(`${base}/obsidian/client.json`)).json();
    assert.deepEqual(client.redirect_uris, [`${base}/obsidian/callback`]);
    assert.equal(client.client_id, `${base}/obsidian/client.json`);
    assert.equal(client.client_name, 'tinyactors news for Obsidian');
    const q = new URLSearchParams({ response_type: 'code', client_id: client.client_id, redirect_uri: client.redirect_uris[0],
      code_challenge: createHash('sha256').update('v'.repeat(43)).digest('base64url'), code_challenge_method: 'S256', state: 'abc' });
    const authorized = await fetch(`${base}/authorize?${q}`, { redirect: 'manual' });
    assert.equal(authorized.status, 302);
    assert.match(authorized.headers.get('location'), /\/login\?state=/);
    const page = await (await fetch(`${base}/obsidian/callback?code=c0de&state=abc`)).text();
    assert.ok(page.includes('href="obsidian://tinyactors-news?code=c0de&amp;state=abc"'), page);
  });

  it('serves the plugin\'s releases from its build, and 404 for what is not there', async () => {
    assert.deepEqual(await (await fetch(`${base}/obsidian/latest.json`)).json(), { version: 'v1', files: { 'main.js': { sha256: sha('main.js bytes') } } });
    const file = await fetch(`${base}/obsidian/files/${sha('main.js bytes')}`);
    assert.equal(await file.text(), 'main.js bytes');
    assert.equal((await fetch(`${base}/obsidian/files/${sha('nope')}`)).status, 404);
    assert.equal((await fetch(`${base}/obsidian/files/%2e%2e%2flatest.json`)).status, 404);
  });

  it('installs from a phone: a page, a script for the vault\'s folder, and the files by name', async () => {
    const bare = await fetch(`${base}/obsidian`, { redirect: 'manual' });
    assert.equal(bare.status, 301);
    assert.equal(bare.headers.get('location'), '/obsidian/');
    const page = await (await fetch(`${base}/obsidian/`)).text();
    assert.ok(page.includes(`curl -fsSL ${base}/obsidian/install.sh | sh`), page);
    const script = await (await fetch(`${base}/obsidian/install.sh`)).text();
    assert.ok(script.includes(`curl -fsSL -o .obsidian/plugins/tinyactors-news/main.js ${base}/obsidian/plugin/main.js`), script);
    assert.ok(script.includes('.obsidian/plugins/tinyactors-news-rescue/manifest.json'), script);
    const main = await fetch(`${base}/obsidian/plugin/main.js`);
    assert.equal(main.headers.get('content-disposition'), 'attachment; filename="main.js"');
    assert.equal(await main.text(), 'main.js bytes');
    assert.equal(await (await fetch(`${base}/obsidian/rescue/main.js`)).text(), 'rescue bytes');
    assert.equal((await fetch(`${base}/obsidian/plugin/styles.css`)).status, 404);   // not in this release
    assert.equal((await fetch(`${base}/obsidian/plugin/data.json`)).status, 404);    // not a file a vault gets
  });
});
