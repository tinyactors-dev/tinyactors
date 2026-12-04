// The news over HTTP (/api/news, as the Obsidian plugin calls it) and the
// plugin's own paths: its OAuth client document, which the server accepts
// without fetching itself, its callback, and its releases.

import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdtempSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { crc32 } from 'node:zlib';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { after, before, describe, it } from 'node:test';
import { serve } from '../lib/http.mjs';
import { stack, sha } from './stack.mjs';

const NOTE = readFileSync(new URL('./fixtures/news/hibernating-carts.md', import.meta.url), 'utf8');
const SLUG = 'hibernating-carts';
const jpeg = (text) => Buffer.concat([Buffer.from([0xff, 0xd8, 0xff, 0xe0]), Buffer.from(text)]);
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
    // a drawing is written into the page: one with a script is refused at its upload
    const scripted = Buffer.from('<svg xmlns="http://www.w3.org/2000/svg"><script>fetch("/")</script></svg>');
    r = await api('PUT', `/api/news/${SLUG}/images/flow.svg`, { token: bob, body: scripted, type: 'image/svg+xml' });
    assert.equal(r.status, 422);
    assert.match(r.value.reason, /^the drawing the element <script> is not one a post's drawing may hold/);
    for (const name of ['cart-states.png', 'memory-by-population.png']) {
      r = await api('PUT', `/api/news/${SLUG}/images/${name}`, { token: bob, body: png(name), type: 'image/png' });
      assert.equal(r.status, 200, JSON.stringify(r.value));
    }
    r = await api('PUT', `/api/news/${SLUG}/images/carts-at-rest.jpg`, { token: bob, body: jpeg('carts-at-rest.jpg'), type: 'image/jpeg' });
    assert.equal(r.status, 200, JSON.stringify(r.value));
    // the same bytes again: the same revision
    const again = await api('PUT', `/api/news/${SLUG}/images/cart-states.png`, { token: bob, body: png('cart-states.png'), type: 'image/png' });
    assert.equal(again.value.revision, r.value.revision);
    assert.equal(again.value.images.length, 3);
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

  it('takes an image in pieces by its signed link: in order, again, resumed, refused out of order, checked at the end', async () => {
    const bytes = jpeg('a photo of carts at rest, sent from a plane '.repeat(8));
    const digest = createHash('sha256').update(bytes).digest('hex');
    const name = 'carts-in-pieces.jpg';
    const open = async (declared = { type: 'image/jpeg', size: bytes.length, sha256: digest }) =>
      api('POST', `/api/news/${SLUG}/images/${name}`, { token: bob, body: JSON.stringify(declared), type: 'application/json' });
    assert.equal((await api('POST', `/api/news/${SLUG}/images/${name}`, { body: '{}', type: 'application/json' })).status, 401);
    assert.equal((await open({ type: 'image/jpeg', size: 6e6, sha256: digest })).status, 422, 'over 5 MB: no slot');
    let slot = await open();
    assert.equal(slot.status, 200, JSON.stringify(slot.value));
    assert.equal(slot.value.answer, 'upload.opened');
    const link = (offset) => { const url = new URL(slot.value.uploadURL); if (offset !== undefined) url.searchParams.set('offset', String(offset)); return url.pathname + url.search; };
    const piece = (offset, body) => api('PUT', link(offset), { body });
    // how much the server holds: opening the slot again says
    const asked = async (declared) => { slot = await open(declared); return slot.value; };

    assert.equal(slot.value.received, 0);
    let r = await piece(0, bytes.subarray(0, 100));
    assert.deepEqual([r.status, r.value.answer, r.value.received], [200, 'upload.received', 100]);
    // its answer was lost: the same piece again changes nothing
    r = await piece(0, bytes.subarray(0, 100));
    assert.deepEqual([r.status, r.value.received], [200, 100]);
    // a piece that does not start where the bytes end: 409, with the length
    r = await piece(150, bytes.subarray(150, 200));
    assert.deepEqual([r.status, r.value.received], [409, 100]);
    r = await piece(50, Buffer.alloc(100));
    assert.deepEqual([r.status, r.value.received], [409, 100], 'other bytes where the server holds some');
    // more than declared
    assert.equal((await piece(100, Buffer.alloc(bytes.length))).status, 413);
    assert.equal((await piece(bytes.length + 1, Buffer.alloc(0))).status, 400);
    // a new slot for the same image resumes from the length it answers
    assert.equal((await asked()).received, 100);
    r = await piece(50, bytes.subarray(50, 200));
    assert.deepEqual([r.status, r.value.received], [200, 200], 'overlapping the bytes held: the rest taken');
    assert.equal(s.gateway.imagesInPieces, 1);
    r = await piece(200, bytes.subarray(200));
    assert.equal(r.status, 200, JSON.stringify(r.value));
    assert.equal(r.value.answer, 'image.saved');
    assert.ok(r.value.images.some((image) => image.name === name && image.sha256 === digest));
    // the last piece again (its answer lost), or the length asked and an empty piece at the end: saved, as before
    assert.equal((await piece(0, bytes.subarray(0, 100))).value.answer, 'upload.received', 'a piece within the bytes held answers their length');
    const again = await piece(200, bytes.subarray(200));
    assert.deepEqual([again.status, again.value.answer, again.value.revision], [200, 'image.saved', r.value.revision]);
    assert.equal((await asked()).received, bytes.length);
    assert.equal((await piece(bytes.length, Buffer.alloc(0))).value.answer, 'image.saved');
    // the whole image by the same link in one PUT, as before pieces
    assert.equal((await api('PUT', link(), { body: bytes })).value.answer, 'image.saved');
    assert.equal((await api('PUT', link(), { body: bytes.subarray(1) })).status, 422, 'a whole PUT of other bytes');
    // pieces of other bytes than declared: refused at the end, and dropped
    const other = Buffer.from(bytes); other[bytes.length - 1] ^= 1;
    const nope = { type: 'image/jpeg', size: bytes.length, sha256: createHash('sha256').update(Buffer.from('nope')).digest('hex') };
    slot = await open(nope);
    assert.equal((await piece(0, other.subarray(0, 100))).status, 200);
    r = await piece(100, other.subarray(100));
    assert.deepEqual([r.status, r.value.received], [422, 0]);
    assert.match(r.value.reason, /sha256/);
    assert.equal((await asked(nope)).received, 0, 'started again from 0');
    // a slow upload that stops: its bytes go when its last slot expires
    assert.equal((await piece(0, other.subarray(0, 100))).status, 200);
    assert.ok(s.gateway.imagesInPieces >= 1);
    await s.advance(15 * 60 * 1000 + 1000);
    assert.equal((await piece(100, other.subarray(100, 200))).status, 403, 'the link expired');
    assert.equal(s.gateway.imagesInPieces, 0, 'the partial bytes are dropped');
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

  it('the zip holds both plugins\' folders, and unzip reads it', async () => {
    const full = mkdtempSync(join(tmpdir(), 'plugin-full-'));
    mkdirSync(join(full, 'files')); mkdirSync(join(full, 'rescue'));
    const files = {};
    for (const name of ['main.js', 'manifest.json', 'styles.css']) {
      writeFileSync(join(full, 'files', sha(`${name} bytes`)), `${name} bytes`);
      files[name] = { sha256: sha(`${name} bytes`) };
    }
    writeFileSync(join(full, 'latest.json'), JSON.stringify({ version: 'v2', files }));
    for (const name of ['main.js', 'manifest.json']) writeFileSync(join(full, 'rescue', name), `rescue ${name}`);
    const other = await serve({ support: s.support, gateway: s.gateway, standinUsers: [], obsidian: pathToFileURL(`${full}/`) });
    try {
      const response = await fetch(`http://127.0.0.1:${other.address().port}/obsidian/tinyactors-news.zip`);
      assert.equal(response.headers.get('content-type'), 'application/zip');
      const zip = Buffer.from(await response.arrayBuffer());
      // read it back through its central directory, each entry's CRC checked
      const end = zip.length - 22;
      assert.equal(zip.readUInt32LE(end), 0x06054b50);
      const got = {};
      for (let at = zip.readUInt32LE(end + 16), n = 0; n < zip.readUInt16LE(end + 10); n++) {
        assert.equal(zip.readUInt32LE(at), 0x02014b50);
        const size = zip.readUInt32LE(at + 20), length = zip.readUInt16LE(at + 28), local = zip.readUInt32LE(at + 42);
        const name = zip.subarray(at + 46, at + 46 + length).toString();
        const data = zip.subarray(local + 30 + zip.readUInt16LE(local + 26), local + 30 + zip.readUInt16LE(local + 26) + size);
        assert.equal(crc32(data), zip.readUInt32LE(at + 16), name);
        got[name] = data.toString();
        at += 46 + length;
      }
      assert.equal(got['tinyactors-news/styles.css'], 'styles.css bytes');
      assert.equal(got['tinyactors-news-rescue/manifest.json'], 'rescue manifest.json');
      assert.equal(Object.keys(got).length, 5);
    } finally { other.close(); }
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
    assert.equal((await fetch(`${base}/obsidian/tinyactors-news.zip`)).status, 404); // not every file is there
    assert.equal((await fetch(`${base}/obsidian/plugin/data.json`)).status, 404);    // not a file a vault gets
  });
});
