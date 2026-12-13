// The news: the newsroom, the posts and the press on the "ecmascript"
// datamodel (QuickJS), with the site processor's stand-in.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stack, sha } from './stack.mjs';

const bob = { githubID: 502, login: 'bob', maintainerOf: ['1001', '1002'] };
const ann = { githubID: 501, login: 'ann', maintainerOf: [] };
const NOTE = readFileSync(new URL('./fixtures/news/hibernating-carts.md', import.meta.url), 'utf8');
const SLUG = 'hibernating-carts';

function ask(s, event, data, caller = bob) {
  return s.support.request('newsroom', event, { repoID: 1001, caller, at: new Date(s.support.wallNow()).toISOString(), ...data });
}
async function image(s, name, bytes = Buffer.from(`png bytes of ${name}`)) {
  const key = `news/${SLUG}/${sha(bytes)}`;
  s.blobs.put(key, bytes);
  return ask(s, 'news.image', { slug: SLUG, name, sha256: sha(bytes), size: bytes.length, type: name.endsWith('.jpg') ? 'image/jpeg' : 'image/png', key });
}

test('a post: saved with its problems, its images, published through the press, then taken off', async () => {
  const s = await stack();
  let r = await ask(s, 'news.save', { slug: SLUG, markdown: NOTE });
  assert.equal(r.event, 'news.saved');
  assert.equal(r.data.state, 'draft');
  assert.deepEqual(r.data.problems.map((p) => p.message), ['the mood image carts-at-rest.jpg is not uploaded', 'the image cart-states.png is not uploaded', 'the image memory-by-population.png is not uploaded']);
  const first = r.data.revision;
  r = await image(s, 'cart-states.png');
  assert.equal(r.event, 'news.image.saved');
  r = await image(s, 'carts-at-rest.jpg');
  r = await image(s, 'memory-by-population.png');
  assert.deepEqual(r.data.problems, []);
  assert.notEqual(r.data.revision, first);
  assert.equal(r.data.preview.ok, true, JSON.stringify(r.data.preview));
  // the same bytes again change nothing
  const again = await image(s, 'memory-by-population.png');
  assert.equal(again.data.revision, r.data.revision);

  // a stale revision is refused; the one seen is published
  assert.equal((await ask(s, 'news.publish', { slug: SLUG, revision: first })).event, 'refused');
  const revision = r.data.revision;
  r = await ask(s, 'news.publish', { slug: SLUG, revision });
  assert.equal(r.event, 'publishing');
  await s.idle();
  const row = s.catalog.news(SLUG);
  assert.equal(row.state, 'published', JSON.stringify(row.failure));
  assert.equal(row.publishedRevision, revision);
  assert.equal(s.site.live[SLUG], 'Shopping carts that sleep between clicks');
  assert.equal(s.site.main.length, 1);
  assert.match(s.site.main[0].subject, /^feat\(website\): news: Shopping carts/);
  assert.deepEqual(s.site.main[0].author, { name: 'bob', email: '502+bob@users.noreply.github.com' });
  assert.match(s.site.files[SLUG].xml, /<section id="what-it-costs-in-memory">/);
  assert.equal((await ask(s, 'news.publish', { slug: SLUG, revision })).event, 'already.published');

  // a heading renamed keeps its section's id once published
  r = await ask(s, 'news.save', { slug: SLUG, markdown: NOTE.replace('## What it costs in memory', '## What a cart costs') });
  assert.equal(r.data.state, 'published');
  r = await ask(s, 'news.publish', { slug: SLUG, revision: r.data.revision });
  await s.idle();
  assert.match(s.site.files[SLUG].xml, /<section id="what-it-costs-in-memory">\n    <heading>What a cart costs</);
  assert.match(s.site.files[SLUG].xml, /<published>2026-01-01<\/published>/);

  r = await ask(s, 'news.unpublish', { slug: SLUG });
  assert.equal(r.event, 'unpublishing');
  await s.idle();
  assert.equal(s.catalog.news(SLUG).state, 'draft');
  assert.equal(s.site.live[SLUG], undefined);
  assert.equal((await ask(s, 'news.unpublish', { slug: SLUG })).event, 'refused');
  assert.deepEqual(s.faults, []);
  await s.support.close();
});

test('only maintainers of tinyactors-dev/tinyactors write news; a publish names a post', async () => {
  const s = await stack();
  let r = await ask(s, 'news.save', { slug: SLUG, markdown: NOTE }, ann);
  assert.equal(r.event, 'refused');
  assert.match(r.data.reason, /only maintainers/);
  r = await ask(s, 'news.save', { slug: 'Not A Slug', markdown: NOTE });
  assert.equal(r.event, 'refused');
  r = await ask(s, 'news.publish', { slug: 'nothing-here', revision: 'x' });
  assert.match(r.data.reason, /no post nothing-here/);
  r = await s.support.request('newsroom', 'news.save', { repoID: null, caller: bob, slug: SLUG, markdown: NOTE });
  assert.match(r.data.reason, /does not know/);
  await s.support.close();
});

test("a post of another site is keyed <site>.<slug>: its page is on that site's origin; an unknown site is refused", async () => {
  const s = await stack();
  const note = NOTE.replace(/!\[[^\n]*\n/g, '').replace('share_image: memory-by-population.png\n', '').replace('mood_image: carts-at-rest.jpg\n', '');
  let r = await ask(s, 'news.save', { slug: `tinyscript.${SLUG}`, markdown: note });
  assert.equal(r.event, 'news.saved', JSON.stringify(r.data));
  assert.deepEqual(r.data.problems, [], 'the front matter names the post by its slug, without its site');
  assert.equal(r.data.url, `https://tinyscript.tinyactors.dev/news/${SLUG}/`);
  r = await ask(s, 'news.publish', { slug: `tinyscript.${SLUG}`, revision: r.data.revision });
  await s.idle();
  assert.equal(s.catalog.news(`tinyscript.${SLUG}`).state, 'published');
  assert.equal(s.catalog.news(`tinyscript.${SLUG}`).url, `https://tinyscript.tinyactors.dev/news/${SLUG}/`);
  assert.equal(s.catalog.news(SLUG), null, "tinyactors.dev's post of the same slug is another post");
  for (const key of ['nowhere.a-post', `tinyactors.${SLUG}`, 'tinyscript.', 'tinyscript.Not-A-Slug']) {
    r = await ask(s, 'news.save', { slug: key, markdown: note });
    assert.equal(r.event, 'refused', key);
  }
  assert.match(r.data.reason, /<site>\.<slug> for tinyscript/);
  await s.support.close();
});

test('the press: one build at a time, what comes meanwhile folded into the next', async () => {
  const s = await stack();
  const post = (slug) => NOTE.replace(/!\[[^\n]*\n/g, '').replace('share_image: memory-by-population.png\n', '').replace('mood_image: carts-at-rest.jpg\n', '').replace(/^title: .*$/m, `title: Post ${slug}`);
  const revisions = {};
  for (const slug of ['a-post', 'b-post', 'c-post']) {
    const r = await ask(s, 'news.save', { slug, markdown: post(slug) });
    assert.deepEqual(r.data.problems, [], slug);
    revisions[slug] = r.data.revision;
  }
  // a's build is held at its first step (idle() would wait for it: none here)
  s.site.hold();
  await ask(s, 'news.publish', { slug: 'a-post', revision: revisions['a-post'] });
  for (let i = 0; i < 100 && !s.site.calls.includes('site.prepare'); i++) await new Promise((r) => setImmediate(r));
  assert.deepEqual(s.site.calls, ['site.prepare']);
  await ask(s, 'news.publish', { slug: 'b-post', revision: revisions['b-post'] });
  await ask(s, 'news.publish', { slug: 'c-post', revision: revisions['c-post'] });
  assert.equal(s.catalog.news('b-post').state, 'publishing');
  s.site.release();
  await s.idle();
  for (const slug of ['a-post', 'b-post', 'c-post']) assert.equal(s.catalog.news(slug).state, 'published', slug);
  assert.equal(s.site.main.length, 2);
  assert.equal(s.site.main[0].subject, 'feat(website): news: Post a-post');
  assert.equal(s.site.main[1].subject, 'feat(website): news: 2 posts (b-post, c-post)');
  await s.support.close();
});

test('a failed build: the post is failed with the build\'s problems; a deploy is tried again', async () => {
  const s = await stack();
  const r = await ask(s, 'news.save', { slug: SLUG, markdown: NOTE });
  await image(s, 'cart-states.png');
  await image(s, 'carts-at-rest.jpg');
  const last = await image(s, 'memory-by-population.png');
  s.site.faults.build = [{ slug: SLUG, line: 0, message: 'cvc-assertion: at most five sentences' }];
  await ask(s, 'news.publish', { slug: SLUG, revision: last.data.revision });
  await s.idle();
  let row = s.catalog.news(SLUG);
  assert.equal(row.state, 'failed');
  assert.equal(row.failure.stage, 'build');
  assert.match(row.failure.problems[0].message, /five sentences/);
  assert.equal(s.site.main.length, 0);

  s.site.faults.deploy = 2;
  await ask(s, 'news.publish', { slug: SLUG, revision: last.data.revision });
  await s.idle();
  assert.equal(s.catalog.news(SLUG).state, 'publishing');
  await s.advance(30_000);
  await s.advance(60_000);
  row = s.catalog.news(SLUG);
  assert.equal(row.state, 'published', JSON.stringify(row.failure));
  assert.equal(r.event, 'news.saved');
  await s.support.close();
});

async function published(s) {
  await ask(s, 'news.save', { slug: SLUG, markdown: NOTE });
  await image(s, 'cart-states.png');
  await image(s, 'carts-at-rest.jpg');
  const last = await image(s, 'memory-by-population.png');
  await ask(s, 'news.publish', { slug: SLUG, revision: last.data.revision });
  await s.idle();
  assert.equal(s.catalog.news(SLUG).state, 'published');
  return last.data.revision;
}

// Found by TinyActors Verify (unpublish-keeps-draft, seed 28): the push of
// an unpublish landed and its answer was lost. The press took that for a
// failed push, so the writer unpublished again; prepare found main
// unchanged, the press said done without a deploy, and the page stayed up.
test('a push whose answer is lost after it landed: main says so, and the live site is made to agree before the writer is told', async () => {
  const s = await stack();
  await published(s);
  s.site.faults.pushLost = 1;
  assert.equal((await ask(s, 'news.unpublish', { slug: SLUG })).event, 'unpublishing');
  await s.idle();
  const row = s.catalog.news(SLUG);
  assert.equal(row.state, 'draft', JSON.stringify(row.failure));
  assert.equal(s.site.live[SLUG], undefined, 'the page is gone');
  assert.equal(s.site.main.length, 2, 'pushed once');
  await s.support.close();
});

// Found by TinyActors Verify (failed-leaves-site, seed 33): a deploy that
// failed four times was told the writer as failed, with the commit on
// main, and the next build's deploy put the post live.
test('a deploy that keeps failing leaves the post publishing, not failed; its build comes back until the site shows it', async () => {
  const s = await stack();
  await ask(s, 'news.save', { slug: SLUG, markdown: NOTE });
  await image(s, 'cart-states.png');
  await image(s, 'carts-at-rest.jpg');
  const last = await image(s, 'memory-by-population.png');
  s.site.faults.deploy = 4;
  await ask(s, 'news.publish', { slug: SLUG, revision: last.data.revision });
  await s.idle();
  for (const wait of [30_000, 60_000, 120_000]) await s.advance(wait);
  assert.equal(s.site.calls.filter((c) => c === 'site.deploy').length, 4);
  assert.equal(s.catalog.news(SLUG).state, 'publishing', 'main has the post: not failed');
  await s.advance(240_000);
  const row = s.catalog.news(SLUG);
  assert.equal(row.state, 'published', JSON.stringify(row.failure));
  assert.equal(s.site.live[SLUG], 'Shopping carts that sleep between clicks');
  assert.equal(s.site.main.length, 1, 'built once');
  await s.support.close();
});

// Waiting is never silent: a deploy that fails for an hour leaves the post
// publishing, and after half an hour get_news says the site has not
// confirmed it yet, with the deploy's last problem; when the site comes
// back, the post is told the truth: published.
test('a post whose build has not settled in half an hour says why it waits; settled later, it is told so', async () => {
  const s = await stack();
  // an access token lasts an hour: sign in for each look
  const news = async () => s.tool((await s.signIn('code-bob')).access_token, 'get_news', { slug: SLUG });
  await ask(s, 'news.save', { slug: SLUG, markdown: NOTE });
  await image(s, 'cart-states.png');
  await image(s, 'carts-at-rest.jpg');
  const last = await image(s, 'memory-by-population.png');
  s.site.faults.deploy = 1000;
  await ask(s, 'news.publish', { slug: SLUG, revision: last.data.revision });
  await s.idle();
  const minute = async (n) => { for (let i = 0; i < n; i++) await s.advance(60_000); };
  await minute(29);
  assert.equal(s.catalog.news(SLUG).waiting ?? null, null, 'not told before half an hour');
  await minute(2);
  let post = await news();
  assert.equal(post.state, 'publishing');
  assert.equal(post.waiting.message, "the site hasn't confirmed it yet");
  assert.match(post.waiting.problem.message, /the deploy failed: wrangler: 500/);
  await minute(30);
  post = await news();
  assert.equal(post.state, 'publishing', 'an hour of failed deploys: still publishing, never failed');
  assert.ok(post.waiting);
  s.site.faults.deploy = 0;
  await minute(10);
  post = await news();
  assert.equal(post.state, 'published', JSON.stringify(post.failure));
  assert.equal(post.waiting, null);
  assert.equal(s.site.live[SLUG], 'Shopping carts that sleep between clicks');
  assert.deepEqual(s.faults.filter((line) => line.startsWith('[error]')), [], 'nothing for the operator before a day');
  await s.support.close();
});

// A day without settling: the operator's monitoring sees it, a line at
// error level naming the post, the commit and the last problem; the
// press keeps trying.
test('a build that has not settled in a day is reported to the operator, and the retries go on', async () => {
  const s = await stack();
  await published(s);
  s.site.faults.deploy = 100_000;
  await ask(s, 'news.unpublish', { slug: SLUG });
  await s.idle();
  for (let i = 0; i < 24 * 60; i++) await s.advance(60_000);
  const reported = s.faults.filter((line) => line.startsWith('[error]'));
  assert.equal(reported.length, 1, s.faults.join('\n'));
  assert.match(reported[0], /^\[error\] press: hibernating-carts has not settled in 86400s: commit c2: the deploy failed: wrangler: 500; still trying$/);
  const deploys = s.site.calls.filter((c) => c === 'site.deploy').length;
  await s.advance(600_000);
  assert.ok(s.site.calls.filter((c) => c === 'site.deploy').length > deploys, 'still trying');
  assert.equal(s.catalog.news(SLUG).state, 'unpublishing');
  await s.support.close();
});

test('a rebuild spawns every post again from the catalog', async () => {
  const s = await stack();
  await ask(s, 'news.save', { slug: SLUG, markdown: NOTE });
  await image(s, 'cart-states.png');
  await image(s, 'carts-at-rest.jpg');
  const last = await image(s, 'memory-by-population.png');
  await ask(s, 'news.publish', { slug: SLUG, revision: last.data.revision });
  await s.idle();
  await s.support.close();
  const again = await stack({ data: s.data, shared: s, rebuild: true });
  const r = await again.support.request('newsroom', 'news.publish', { repoID: 1001, caller: bob, slug: SLUG, revision: last.data.revision });
  assert.equal(r.event, 'already.published');
  await again.support.close();
});

test('a publish of the revision a build is already publishing is accepted; another revision is refused until it ends', async () => {
  const s = await stack();
  const plain = NOTE.replace(/!\[[^\n]*\n/g, '').replace('share_image: memory-by-population.png\n', '').replace('mood_image: carts-at-rest.jpg\n', '');
  const saved = await ask(s, 'news.save', { slug: SLUG, markdown: plain });
  s.site.hold();
  assert.equal((await ask(s, 'news.publish', { slug: SLUG, revision: saved.data.revision })).event, 'publishing');
  for (let i = 0; i < 100 && !s.site.calls.includes('site.prepare'); i++) await new Promise((r) => setImmediate(r));
  // the same note published from a second device while the build runs
  const again = await ask(s, 'news.publish', { slug: SLUG, revision: saved.data.revision });
  assert.equal(again.event, 'publishing', JSON.stringify(again.data));
  assert.equal(again.data.revision, saved.data.revision);
  // a different revision (the note edited meanwhile) waits for the build
  const edited = await ask(s, 'news.save', { slug: SLUG, markdown: plain.replace('Most carts', 'Many carts') });
  const other = await ask(s, 'news.publish', { slug: SLUG, revision: edited.data.revision });
  assert.equal(other.event, 'refused');
  assert.match(other.data.reason, /a build of hibernating-carts is running/);
  s.site.release();
  await s.idle();
  assert.equal(s.site.main.length, 1, 'built once');
  assert.equal(s.catalog.news(SLUG).publishedRevision, saved.data.revision);
  await s.support.close();
});

test('a crash after a save the snapshot lacks: each post takes its catalog row again, which holds every acknowledged save', async () => {
  const s = await stack();
  await ask(s, 'news.save', { slug: SLUG, markdown: NOTE });
  await image(s, 'cart-states.png');
  await image(s, 'carts-at-rest.jpg');
  await s.idle();
  await s.support.snapshot();
  // acknowledged and written to the catalog, then the host crashes before its next snapshot
  const last = await image(s, 'memory-by-population.png');
  assert.equal(last.event, 'news.image.saved');
  // a post the snapshot does not know at all
  await ask(s, 'news.save', { slug: 'payments', markdown: NOTE.replace(/^title: .*$/m, 'title: Payments') });
  await s.idle();
  clearTimeout(s.support.timer);
  clearInterval(s.support.periodic);
  s.support.host.close();
  s.support.store.close();

  const again = await stack({ data: s.data, shared: s });
  assert.equal(again.support.restored, true);
  await again.idle();
  const ask2 = (event, data) => again.support.request('newsroom', event, { repoID: 1001, caller: bob, at: new Date(again.support.wallNow()).toISOString(), ...data });
  const r = await ask2('news.publish', { slug: SLUG, revision: last.data.revision });
  assert.equal(r.event, 'publishing', JSON.stringify(r.data));
  assert.deepEqual(r.data.images.map((i) => i.name).sort(), ['cart-states.png', 'carts-at-rest.jpg', 'memory-by-population.png']);
  const other = await ask2('news.save', { slug: 'payments', markdown: NOTE.replace(/^title: .*$/m, 'title: Payments, again') });
  assert.equal(other.event, 'news.saved', 'the post made after the snapshot is there again');
  await again.idle();
  await again.support.close();
});
