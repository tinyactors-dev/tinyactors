// The site processor against a real git: a bare repository stands for
// GitHub, small node scripts for the website's build and deploy, a fake
// fetch for the live site.

import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { Site, pagesOf } from '../lib/processors/site.mjs';
import { MemoryBlobs } from '../lib/processors/blobs.mjs';
import { commit as commitOf } from '../lib/news/press.mjs';

const NOTE = readFileSync(new URL('./fixtures/news/hibernating-carts.md', import.meta.url), 'utf8');
const SLUG = 'hibernating-carts';
const git = (cwd, ...args) => execFileSync('git', args, { cwd, encoding: 'utf8',
  env: { ...process.env, GIT_AUTHOR_NAME: 't', GIT_AUTHOR_EMAIL: 't@t', GIT_COMMITTER_NAME: 't', GIT_COMMITTER_EMAIL: 't@t' } }).trim();

// The build: refuses a post that says FAILME, as the schema would, naming its file and line.
const BUILD = `const fs = require('fs');
for (const f of fs.existsSync('content/news') ? fs.readdirSync('content/news') : []) {
  const lines = fs.readFileSync('content/news/' + f, 'utf8').split('\\n');
  const at = lines.findIndex((l) => l.includes('FAILME'));
  if (at >= 0) { console.error('content/news/' + f + ':' + (at + 1) + ': cvc-assertion: at most five sentences'); process.exit(1); }
}`;
const DEPLOY = `if (process.env.CLOUDFLARE_API_TOKEN !== 'cf-token') { console.error('wrangler: no token'); process.exit(1); }
require('fs').writeFileSync('../deployed', require('child_process').execFileSync('git', ['rev-parse', 'HEAD']).toString());`;

function world() {
  const root = mkdtempSync(join(tmpdir(), 'site-'));
  const origin = join(root, 'origin.git'), seed = join(root, 'seed');
  git(root, 'init', '--quiet', '--bare', '--initial-branch=main', origin);
  mkdirSync(join(seed, 'website', 'content', 'guides'), { recursive: true });
  mkdirSync(join(seed, 'website', 'content', 'images'), { recursive: true });
  writeFileSync(join(seed, 'website', 'content', 'guides', 'hibernation.xml'),
    '<?xml version="1.0"?>\n<page xmlns="https://www.tinyactors.dev/ns/site" id="guide-hibernation" path="/guides/hibernation/">\n</page>\n');
  writeFileSync(join(seed, 'website', 'content', 'images', 'bob.jpg'), 'bob');
  writeFileSync(join(seed, 'website', 'published-urls.txt'), '/\n/guides/hibernation/\n');
  git(seed, 'init', '--quiet', '--initial-branch=main');
  git(seed, 'add', '.');
  git(seed, 'commit', '--quiet', '-m', 'the site');
  git(seed, 'push', '--quiet', origin, 'main');
  const blobs = new MemoryBlobs({ secret: 's', base: 'https://support.test' });
  blobs.put('news/cart', Buffer.from('cart png'));
  blobs.put('news/memory', Buffer.from('memory png'));
  blobs.put('news/mood', Buffer.from('mood jpg'));
  const live = {};
  const site = new Site({
    checkout: join(root, 'checkout'), remote: origin, blobs, cloudflareToken: 'cf-token',
    build: [process.execPath, ['-e', BUILD]], deploy: [process.execPath, ['-e', DEPLOY]],
    portrait: async (login) => Buffer.from(`avatar of ${login}`),
    fetch: async (url) => {
      const slug = /\/news\/([^/]+)\//.exec(url)[1];
      return live[slug] ? new Response(`<title>${live[slug]}</title>`, { status: 200 }) : new Response('', { status: 404 });
    },
  });
  return { root, origin, seed, site, live };
}

const job = (writer = { login: 'bob', githubID: 502 }, markdown = NOTE) => ({
  slug: SLUG, action: 'publish', revision: 'r1', markdown, sections: [], title: 'Shopping carts that sleep between clicks',
  url: `https://tinyactors.dev/news/${SLUG}/`, day: '2026-12-04', author: writer, writer,
  images: [{ name: 'cart-states.png', key: 'news/cart' }, { name: 'memory-by-population.png', key: 'news/memory' }, { name: 'carts-at-rest.jpg', key: 'news/mood' }],
});

test('prepare writes the post, its images and its URL, builds and commits as the writer; push and deploy', async () => {
  const w = world();
  const jobs = [job()];
  const prepared = await w.site.processor('site.prepare', { jobs, commit: commitOf(jobs) });
  assert.equal(prepared.event, 'site.prepared', JSON.stringify(prepared));
  const website = join(w.root, 'checkout', 'website');
  const xml = readFileSync(join(website, 'content', 'news', `${SLUG}.xml`), 'utf8');
  assert.match(xml, /<link to="guide-hibernation" section="a-store-and-a-bound">hibernation guide<\/link>/);
  assert.match(xml, /<author src="..\/images\/bob.jpg" href="https:\/\/github.com\/bob">bob<\/author>/);
  assert.equal(readFileSync(join(website, 'content', 'images', 'news', SLUG, 'cart-states.png'), 'utf8'), 'cart png');
  assert.equal(readFileSync(join(website, 'content', 'images', 'news', SLUG, 'carts-at-rest.jpg'), 'utf8'), 'mood jpg', 'the mood image is written with the others');
  assert.equal(readFileSync(join(website, 'published-urls.txt'), 'utf8'), `/\n/guides/hibernation/\n/news/${SLUG}/\n`);
  assert.equal(git(join(w.root, 'checkout'), 'log', '-1', '--format=%an <%ae>|%cn|%s'),
    'bob <502+bob@users.noreply.github.com>|tinyactors-support|feat(website): news: Shopping carts that sleep between clicks');
  assert.equal((await w.site.processor('site.push', { commit: prepared.data.commit })).event, 'site.pushed');
  // the same again changes nothing
  assert.equal((await w.site.processor('site.prepare', { jobs, commit: commitOf(jobs) })).event, 'site.unchanged');
});

test('a push refused because main moved is rebased once and pushed; deploy and verify', async () => {
  const w = world();
  const jobs = [job()];
  const prepared = await w.site.processor('site.prepare', { jobs, commit: commitOf(jobs) });
  assert.equal(prepared.event, 'site.prepared');
  // someone else pushes meanwhile
  writeFileSync(join(w.seed, 'README.md'), 'another change\n');
  git(w.seed, 'add', '.');
  git(w.seed, 'commit', '--quiet', '-m', 'docs: another change');
  git(w.seed, 'push', '--quiet', w.origin, 'main');
  const pushed = await w.site.processor('site.push', { commit: prepared.data.commit });
  assert.equal(pushed.event, 'site.pushed', JSON.stringify(pushed));
  assert.notEqual(pushed.data.commit, prepared.data.commit);
  assert.equal(git(w.root, '--git-dir', w.origin, 'log', '-2', '--format=%s', 'main'),
    'feat(website): news: Shopping carts that sleep between clicks\ndocs: another change');
  assert.equal((await w.site.processor('site.deploy', { commit: pushed.data.commit })).event, 'site.deployed');
  assert.equal(readFileSync(join(w.root, 'checkout', 'deployed'), 'utf8').trim(), pushed.data.commit);
  const checks = [{ slug: SLUG, url: `https://tinyactors.dev/news/${SLUG}/`, present: true, title: 'Shopping carts that sleep between clicks' }];
  assert.deepEqual((await w.site.processor('site.verify', { checks })).data.results, [{ slug: SLUG, ok: false, status: 404 }]);
  w.live[SLUG] = 'Shopping carts that sleep between clicks';
  assert.deepEqual((await w.site.processor('site.verify', { checks })).data.results, [{ slug: SLUG, ok: true, status: 200 }]);
});

test('a failed build leaves main as it was and names the post; a missing portrait is fetched; unpublish removes the files', async () => {
  const w = world();
  const failing = [job({ login: 'Cy', githubID: 503 }, NOTE.replace('Each cart is an actor', 'FAILME Each cart is an actor'))];
  const refused = await w.site.processor('site.prepare', { jobs: failing, commit: commitOf(failing) });
  assert.equal(refused.event, 'site.refused');
  assert.equal(refused.data.stage, 'build');
  assert.equal(refused.data.problems[0].slug, SLUG);
  assert.match(refused.data.problems[0].message, /at most five sentences \(line \d+ of the page's XML\)/);
  const checkout = join(w.root, 'checkout');
  assert.equal(existsSync(join(checkout, 'website', 'content', 'news', `${SLUG}.xml`)), false);
  assert.equal(git(checkout, 'status', '--porcelain'), '');

  const jobs = [job({ login: 'Cy', githubID: 503 })];
  assert.equal((await w.site.processor('site.prepare', { jobs, commit: commitOf(jobs) })).event, 'site.prepared');
  assert.equal(readFileSync(join(checkout, 'website', 'content', 'images', 'cy.png'), 'utf8'), 'avatar of Cy');
  assert.match(readFileSync(join(checkout, 'website', 'content', 'news', `${SLUG}.xml`), 'utf8'), /src="..\/images\/cy.png"/);
  assert.equal((await w.site.processor('site.push', {})).event, 'site.pushed');

  const removal = [{ slug: SLUG, action: 'unpublish', title: SLUG, writer: { login: 'Cy', githubID: 503 }, images: [] }];
  assert.equal((await w.site.processor('site.prepare', { jobs: removal, commit: commitOf(removal) })).event, 'site.prepared');
  assert.equal(existsSync(join(checkout, 'website', 'content', 'news', `${SLUG}.xml`)), false);
  assert.equal(existsSync(join(checkout, 'website', 'content', 'images', 'news', SLUG)), false);
  assert.match(readFileSync(join(checkout, 'website', 'published-urls.txt'), 'utf8'), /\/news\/hibernating-carts\//);
});

test('a deploy without the Cloudflare token is refused; the pages are read from the checkout', async () => {
  const w = world();
  w.site.cloudflareToken = null;
  const refused = await w.site.processor('site.deploy', {});
  assert.equal(refused.event, 'site.refused');
  assert.match(refused.data.problems[0].message, /CLOUDFLARE_API_TOKEN/);
  assert.deepEqual(pagesOf(join(w.seed, 'website', 'content')), { '/guides/hibernation/': 'guide-hibernation' });
});

// A second site, tinyscript.tinyactors.dev, on main; a post of it.
function withTinyscript(w) {
  const tinyscript = join(w.seed, 'website', 'sites', 'tinyscript');
  mkdirSync(join(tinyscript, 'content', 'pages'), { recursive: true });
  mkdirSync(join(tinyscript, 'content', 'images'), { recursive: true });
  writeFileSync(join(tinyscript, 'content', 'site.xml'),
    '<site xmlns="https://www.tinyactors.dev/ns/site"><audiences><audience id="embedder"/><audience id="script-author"/></audiences></site>\n');
  writeFileSync(join(tinyscript, 'content', 'pages', 'architecture.xml'),
    '<?xml version="1.0"?>\n<page xmlns="https://www.tinyactors.dev/ns/site" id="architecture" path="/architecture/">\n</page>\n');
  writeFileSync(join(tinyscript, 'content', 'images', 'bob.jpg'), 'bob');
  writeFileSync(join(tinyscript, 'published-urls.txt'), '/\n');
  git(w.seed, 'add', '.');
  git(w.seed, 'commit', '--quiet', '-m', 'the tinyscript site');
  git(w.seed, 'push', '--quiet', w.origin, 'main');

  const note = NOTE.replace('slug: hibernating-carts', 'slug: first-release')
    .replace('https://tinyactors.dev/guides/hibernation/#a-store-and-a-bound', 'https://tinyscript.tinyactors.dev/architecture/');
  return [{ ...job(undefined, note), slug: 'tinyscript.first-release', url: 'https://tinyscript.tinyactors.dev/news/first-release/' }];
}

test("a post keyed <site>.<slug> is written, built and deployed in that site's directory, for its audiences", async () => {
  const w = world();
  const jobs = withTinyscript(w);
  const prepared = await w.site.processor('site.prepare', { jobs, commit: commitOf(jobs) });
  assert.equal(prepared.event, 'site.prepared', JSON.stringify(prepared));
  const checkout = join(w.root, 'checkout'), site = join(checkout, 'website', 'sites', 'tinyscript');
  const xml = readFileSync(join(site, 'content', 'news', 'first-release.xml'), 'utf8');
  assert.match(xml, /<page xmlns="[^"]+" id="news-first-release" path="\/news\/first-release\/">/);
  assert.match(xml, /<purpose kind="news" for="embedder script-author"\/>/, "the site's audiences");
  assert.match(xml, /<link to="architecture">/, "a link to the post's own site names its page");
  assert.equal(readFileSync(join(site, 'content', 'images', 'news', 'first-release', 'cart-states.png'), 'utf8'), 'cart png');
  assert.equal(readFileSync(join(site, 'published-urls.txt'), 'utf8'), '/\n/news/first-release/\n');
  assert.equal(existsSync(join(checkout, 'website', 'content', 'news', 'first-release.xml')), false, 'nothing in tinyactors.dev');
  assert.equal((await w.site.processor('site.push', {})).event, 'site.pushed');
  assert.equal((await w.site.processor('site.deploy', {})).event, 'site.deployed');
  assert.equal(existsSync(join(checkout, 'website', 'sites', 'deployed')), true, 'tinyscript deployed (its deploy writes ../deployed)');
  assert.equal(existsSync(join(checkout, 'deployed')), false, 'tinyactors.dev not deployed');
  assert.deepEqual(Site.sitesOf(['website/content/news/a.xml', 'website/sites/tinyscript/content/news/b.xml', 'README.md']), ['tinyactors', 'tinyscript']);
});

// The press deploys main as it is when main has the posts already (an
// earlier push landed, its answer lost): main's head then is whatever came
// last, here another maintainer's commit, whose diff names no site. The
// posts' keys name the sites to deploy.
test("a deploy of main's head deploys the sites of the posts it names, beyond what its last commit changed", async () => {
  const w = world();
  const jobs = withTinyscript(w);
  const prepared = await w.site.processor('site.prepare', { jobs, commit: commitOf(jobs) });
  assert.equal(prepared.event, 'site.prepared');
  assert.equal((await w.site.processor('site.push', {})).event, 'site.pushed');
  writeFileSync(join(w.seed, 'README.md'), 'another change\n');
  git(w.seed, 'pull', '--quiet', '--rebase', w.origin, 'main');
  git(w.seed, 'add', '.');
  git(w.seed, 'commit', '--quiet', '-m', 'docs: another change');
  git(w.seed, 'push', '--quiet', w.origin, 'main');

  const unchanged = await w.site.processor('site.prepare', { jobs, commit: commitOf(jobs) });
  assert.equal(unchanged.event, 'site.unchanged', JSON.stringify(unchanged));
  assert.equal(unchanged.data.commit, git(w.root, '--git-dir', w.origin, 'rev-parse', 'main'), "it names main's head");
  const deployed = await w.site.processor('site.deploy', { commit: unchanged.data.commit, keys: jobs.map((j) => j.slug) });
  assert.equal(deployed.event, 'site.deployed', JSON.stringify(deployed));
  const checkout = join(w.root, 'checkout');
  assert.equal(readFileSync(join(checkout, 'website', 'sites', 'deployed'), 'utf8').trim(), unchanged.data.commit, "tinyscript deployed at main's head");
});
