// The Markdown converter (lib/news/): total, deterministic, every problem
// at once with its line, and the example of website/docs/news-markdown.md
// converted byte for byte to the post the website validates.

import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import { test } from 'node:test';
import { convert, headingID } from '../lib/news/markdown.mjs';
import { sha256 } from '../lib/news/sha256.mjs';
import { check, imageRefusal, preview, revision } from '../lib/news/post.mjs';
import * as post from '../lib/news/post.mjs';
import { batch, commit, fold, outcome } from '../lib/news/press.mjs';

const fixture = (name) => readFileSync(new URL(`./fixtures/news/${name}`, import.meta.url), 'utf8');
const EXAMPLE = {
  slug: 'hibernating-carts', date: '2026-12-04',
  author: { name: 'Dario Hamidi', src: '../images/dhamidi.jpg', href: 'https://github.com/dhamidi' },
  images: { 'cart-states.png': {}, 'memory-by-population.png': {}, 'carts-at-rest.jpg': {} },
  sections: ['one-actor-per-cart', 'what-it-costs', 'what-we-would-change'],
  pages: { '/guides/hibernation/': 'guide-hibernation' },
};

test('the example of news-markdown.md is the website\'s example post, byte for byte, every time', () => {
  const first = convert(fixture('hibernating-carts.md'), EXAMPLE);
  assert.deepEqual(first.problems, []);
  assert.equal(first.xml, fixture('hibernating-carts.xml'));
  assert.equal(convert(fixture('hibernating-carts.md'), EXAMPLE).xml, first.xml);
  // the fixture is the website's (kit/test/news/), when the checkout has it
  const site = new URL('../../website/kit/test/news/hibernating-carts.xml', import.meta.url);
  if (existsSync(site)) assert.equal(readFileSync(site, 'utf8'), first.xml);
  assert.deepEqual(first.images, ['cart-states.png', 'memory-by-population.png', 'carts-at-rest.jpg'], 'the mood image goes to the site too');
});

test('a mood image: an image of the post the post need not show, uploaded, drawn behind the page', () => {
  const note = (mood) => `---\ntitle: Mood\ndescription: A post with a mood image.\nmood_image: ${mood}\n---\nLede.\n\n## Section\n\nText.\n`;
  const ok = convert(note('Forest.JPEG'.toLowerCase()), { slug: 'mood', images: { 'forest.jpg': {} } });
  assert.deepEqual(ok.problems, []);
  assert.match(ok.xml, /^  <mood src="..\/images\/news\/mood\/forest.jpg"\/>$/m, 'a .jpeg is kept as .jpg');
  assert.deepEqual(ok.images, ['forest.jpg']);
  assert.deepEqual(convert(note('forest.jpg'), { slug: 'mood', images: {} }).problems.map((p) => [p.line, p.message]),
    [[4, 'the mood image forest.jpg is not uploaded']]);
  assert.match(convert(note('Big Forest.png'), { slug: 'mood', images: {} }).problems[0].message, /^mood_image Big Forest.png is not a picture's name/);
});

test('a first publish names its sections by their headings; a link to the site names its page only when the site has it', () => {
  const { sections, xml } = convert(fixture('hibernating-carts.md'), { ...EXAMPLE, sections: [], pages: {} });
  assert.deepEqual(sections, ['one-actor-per-cart', 'what-it-costs-in-memory', 'what-we-would-change']);
  assert.match(xml, /<link href="https:\/\/tinyactors.dev\/guides\/hibernation\/#a-store-and-a-bound">/);
});

test('every problem at once, each with its line, and no XML', () => {
  const { problems, xml } = convert(fixture('refused.md'), { slug: 'refused', images: {} });
  assert.equal(xml, null);
  const lines = (pattern) => problems.filter((p) => pattern.test(p.message)).map((p) => p.line);
  assert.deepEqual(lines(/the title ends with a period/), [2]);
  assert.deepEqual(lines(/ends as a sentence does/), [3]);
  assert.deepEqual(problems.filter((p) => p.line === 4), [], 'an old note\'s kind is ignored');
  assert.deepEqual(lines(/unknown front matter key colour/), [6]);
  assert.deepEqual(lines(/not an https URL/), [9]);
  assert.deepEqual(lines(/HTML is not part of a post/), [9]);
  assert.deepEqual(lines(/only one paragraph, the lede/), [11]);
  assert.deepEqual(lines(/a # heading/), [13]);
  assert.deepEqual(lines(/quotation/), [17]);
  assert.deepEqual(lines(/a table/), [19]);
  assert.deepEqual(lines(/horizontal rule/), [21]);
  assert.deepEqual(lines(/the language rust/), [23]);
  assert.deepEqual(lines(/a list inside a list/), [28]);
  assert.deepEqual(lines(/no-alt.png needs its alt text/), [30]);
  assert.deepEqual(lines(/the image no-alt.png is not uploaded/), [30]);
  assert.deepEqual(lines(/an image stands alone/), [32]);
  assert.deepEqual(lines(/footnote/), [32, 34]);
  assert.deepEqual(lines(/hard line break/), [36]);
  assert.deepEqual(lines(/a ### heading/), [39]);
  assert.deepEqual(lines(/a section with nothing/), [41]);
  assert.deepEqual(lines(/the share image missing.png is not uploaded/), [5]);
  assert.deepEqual(problems.map((p) => p.line), problems.map((p) => p.line).slice().sort((a, b) => a - b), 'in line order');
});

test('a share image the post does not show is a picture for the card: uploaded, written, its alt the title', () => {
  const note = '---\ntitle: Cards\ndescription: D.\nshare_image: card.jpg\n---\nLede.\n\n## S\n\nA.\n';
  const missing = convert(note, { slug: 'x' });
  assert.deepEqual(missing.problems, [{ line: 4, message: 'the share image card.jpg is not uploaded' }]);
  const done = convert(note, { slug: 'x', images: { 'card.jpg': { sha256: 'h' } } });
  assert.deepEqual(done.problems, []);
  assert.deepEqual(done.images, ['card.jpg']);
  assert.ok(done.xml.includes('<share src="../images/news/x/card.jpg" alt="Cards"/>'), done.xml);
  const shown = convert(note.replace('A.\n', '![A card.](card.jpg)\n'), { slug: 'x', images: { 'card.jpg': { sha256: 'h' } } });
  assert.ok(shown.xml.includes('<share src="../images/news/x/card.jpg"/>'), shown.xml);
});

test('a post is news, with no limits on words or sentences; an old note\'s kind is ignored; code as written', () => {
  const post = (body, heading = 'Section', extra = '') => `---\ntitle: Limits\ndescription: What the schema counts.\n${extra}---\nLede.\n\n## ${heading}\n\n${body}\n`;
  const many = 'One. Two. Three. Four. Five. Six. Seven.';
  const long = Array.from({ length: 80 }, (_, i) => `w${i}`).join(' ') + '.';
  const nine = 'A heading of many more words than eight, written by a person';
  const free = convert(post(`${many} ${long}`, nine), { slug: 'x' });
  assert.deepEqual(free.problems, []);
  assert.match(free.xml, /<purpose kind="news" /);
  assert.ok(free.xml.includes(`<passage>${many} ${long}</passage>`), free.xml);
  assert.ok(free.xml.includes(`<heading>${nine}</heading>`), free.xml);
  const title = convert(`---\ntitle: ${nine}\ndescription: D.\n---\nL.\n\n## S\n\nA.\n`, { slug: 'x' });
  assert.deepEqual(title.problems, []);
  for (const kind of ['explanation', 'how-to', 'essay'])
    assert.equal(convert(post('A.', 'S', `kind: ${kind}\n`), { slug: 'x' }).xml, convert(post('A.', 'S'), { slug: 'x' }).xml);
  assert.match(convert(post('A.', '`` ``'), { slug: 'x' }).problems.map((p) => p.message).join('\n'), /a heading has words/);
  const code = convert(post('```\na ]]> b\n```'), { slug: 'x' }).xml;
  assert.ok(code.includes('<code language="text"><![CDATA[\na ]]]]><![CDATA[> b\n]]></code>'), code);
  assert.equal(headingID('2 ways to *wake* `actors`'), 's-2-ways-to-wake-actors');
  const twice = convert(`---\ntitle: T\ndescription: D.\n---\nLede.\n\n## Same\n\nA.\n\n## Same\n\nB.\n`, { slug: 'x' });
  assert.deepEqual(twice.sections, ['same', 'same-2']);
  assert.match(convert(`---\ntitle: A **strong** title\ndescription: D.\n---\nL.\n\n## S\n\nA.\n`, { slug: 'x' }).problems[0].message, /strong text is not allowed in the title/);
});

test('a revision is the hash of the Markdown and its images; SHA-256 in plain JavaScript is node:crypto\'s', () => {
  for (const text of ['', 'abc', 'é ü 漢字 🎉', 'x'.repeat(1000)])
    assert.equal(sha256(text), createHash('sha256').update(text, 'utf8').digest('hex'));
  const images = { 'a.png': { sha256: 'aa' } };
  assert.equal(revision('md', images), revision('md', { 'a.png': { sha256: 'aa' } }));
  assert.notEqual(revision('md', images), revision('md', { 'a.png': { sha256: 'ab' } }));
  assert.notEqual(revision('md', images), revision('md2', images));
});

test('images: png, jpeg or webp of at most 5 MB, named as the site keeps them', () => {
  const file = { name: 'a-chart.png', type: 'image/png', size: 10, sha256: 'a'.repeat(64) };
  assert.equal(imageRefusal(file), null);
  assert.match(imageRefusal({ ...file, type: 'image/gif' }), /image\/gif is not an image the site shows/);
  assert.match(imageRefusal({ ...file, size: 5 * 1024 * 1024 + 1 }), /at most 5242880 bytes/);
  assert.match(imageRefusal({ ...file, name: 'photo.jpeg', type: 'image/jpeg' }), /name photo.jpeg as photo.jpg/);
  assert.match(imageRefusal({ ...file, name: 'a.jpg' }), /name it .png/);
});

test('the share preview says what to fix', () => {
  const card = preview('x', { title: 'T'.repeat(61), description: 'Too short.', shareImage: 'a.png' }, {});
  assert.equal(card.ok, false);
  assert.deepEqual(card.fix.map((f) => f.split(' ')[0]), ['shorten', 'lengthen', 'upload']);
  const checked = check('hibernating-carts', fixture('hibernating-carts.md'), { 'cart-states.png': { sha256: '1' }, 'memory-by-population.png': { sha256: '2' }, 'carts-at-rest.jpg': { sha256: '3' } });
  assert.equal(checked.preview.ok, true);
  assert.equal(checked.preview.image.url, 'https://tinyactors.dev/assets/images/news/hibernating-carts/memory-by-population.png');
});

test('the press folds a post\'s jobs into one, builds in slug order, and tells each post its own outcome', () => {
  let queue = fold({}, { slug: 'b', action: 'publish', revision: '1', title: 'B', writer: { login: 'bob', githubID: 502 } });
  queue = fold(queue, { slug: 'a', action: 'unpublish', title: 'a', writer: { login: 'ann', githubID: 501 } });
  queue = fold(queue, { slug: 'b', action: 'publish', revision: '2', title: 'B', writer: { login: 'bob', githubID: 502 } });
  const jobs = batch(queue);
  assert.deepEqual(jobs.map((j) => [j.slug, j.revision ?? null]), [['a', null], ['b', '2']]);
  const c = commit(jobs);
  assert.equal(c.subject, 'feat(website): news: 2 posts (a, b)');
  assert.deepEqual(c.author, { name: 'ann', email: '501+ann@users.noreply.github.com' });
  assert.match(c.body, /Co-authored-by: bob <502\+bob@users.noreply.github.com>/);
  const result = { ok: true, commit: 'c1', results: [{ slug: 'a', ok: true, status: 404 }, { slug: 'b', ok: false, status: 200 }] };
  assert.equal(outcome(jobs[0], result).ok, true);
  const b = outcome(jobs[1], result);
  assert.equal(b.ok, false);
  assert.equal(b.stage, 'verify');
});

test('a post saved under older rules is checked again when it is read: its problems are today\'s', () => {
  const markdown = '---\ntitle: Cards\ndescription: A card for this post.\nshare_image: card.jpg\n---\nLede.\n\n## S\n\nA.\n';
  const images = { 'card.jpg': { sha256: 'a'.repeat(64), size: 3, type: 'image/jpeg', key: 'k' } };
  const stale = Object.assign(post.fresh('cards'), { markdown, images, revision: revision(markdown, images), problems: [{ line: 4, message: 'an old rule' }] });
  assert.deepEqual(post.current(stale).problems, []);
  assert.deepEqual(post.view(stale).problems, []);
  assert.deepEqual(post.restore('cards', stale).problems, []);
  assert.equal(post.publishRefusal(stale, stale.revision), null);
  assert.equal(post.current(post.fresh('x')).problems.length, 0);
});

test('a drawing (.svg) is a figure, written into the page, its alt text its description; never a share or mood image', () => {
  const note = (body, front = '') => `---\ntitle: Drawn\ndescription: A post with a drawing.\n${front}---\nLede.\n\n## Section\n\n${body}\n`;
  const ok = convert(note('![An order: placed, then `paid`.](order-flow.svg)'), { slug: 'drawn', images: { 'order-flow.svg': {} } });
  assert.deepEqual(ok.problems, []);
  assert.match(ok.xml, /    <figure src="..\/images\/news\/drawn\/order-flow.svg">\n      <description>An order: placed, then <code>paid<\/code>.<\/description>\n    <\/figure>/);
  assert.deepEqual(ok.images, ['order-flow.svg']);
  assert.deepEqual(convert(note('![An order.](flow.svg "A caption")'), { slug: 'drawn', images: { 'flow.svg': {} } }).problems.map((p) => p.message),
    ['the drawing flow.svg shows its alt text under it: give it no caption']);
  assert.deepEqual(convert(note('![](flow.svg)'), { slug: 'drawn', images: { 'flow.svg': {} } }).problems.map((p) => p.message),
    ['the image flow.svg needs its alt text: ![what it shows](flow.svg)']);
  assert.match(convert(note('Text.', 'share_image: flow.svg\n'), { slug: 'drawn', images: { 'flow.svg': {} } }).problems[0].message,
    /^share_image flow.svg is not a picture's name .*a share card is a picture/);
  assert.match(convert(note('Text.', 'mood_image: flow.svg\n'), { slug: 'drawn', images: { 'flow.svg': {} } }).problems[0].message,
    /^mood_image flow.svg is not a picture's name/);
});
