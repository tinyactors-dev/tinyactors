// What the repository browser draws (lib/app/source/repositories/view.js)
// and how it reads a commit message (markdown.js: GitHub's Markdown through
// micromark), as the HTML strings the app puts on the page: no browser.

import assert from 'node:assert/strict';
import { describe, it } from 'node:test';
import { inline, parts, preview, render } from '../lib/app/source/repositories/markdown.js';
import * as view from '../lib/app/source/repositories/view.js';

const NOW = Date.UTC(2026, 11, 5, 12);
const BODY = [
  'Host.restore read the clock **before** the offset was set, so the first',
  'deadline after a restore came early by the snapshot\'s age.',
  '',
  '- [x] set `ticks_offset` first',
  '- [ ] then advance the clocks',
  '',
  '| clock | before | after |',
  '| --- | --- | --- |',
  '| wall | ~~early~~ | on time |',
  '',
  'See https://tinyactors.dev/guides/snapshots/ and [the guide][g].[^1]',
  '',
  '[g]: https://tinyactors.dev/guides/',
  '[^1]: Found by the scale gate.',
  '',
  'Fixes-issue: tinyactors:tinyactors-napi:7',
  'Co-Authored-By: Ann <ann@example.com>',
].join('\n');

describe('a commit message as GitHub\'s Markdown', () => {
  it('renders GFM: task lists, tables, strikethrough, autolinked URLs, references, footnotes', () => {
    const html = render(parts(BODY).prose);
    assert.match(html, /<strong>before<\/strong>/);
    assert.match(html, /<input type="checkbox" disabled="" checked="" \/> set <code>ticks_offset<\/code> first/);
    assert.match(html, /<input type="checkbox" disabled="" \/> then advance/);
    assert.match(html, /<table>[\s\S]*<th>clock<\/th>[\s\S]*<td><del>early<\/del><\/td>/);
    assert.match(html, /<a href="https:\/\/tinyactors.dev\/guides\/snapshots\/">https:\/\/tinyactors.dev\/guides\/snapshots\/<\/a>/, 'a URL autolinked');
    assert.match(html, /<a href="https:\/\/tinyactors.dev\/guides\/">the guide<\/a>/, 'a reference link');
    assert.match(html, /<section data-footnotes="" class="footnotes">[\s\S]*Found by the scale gate/);
  });

  it('keeps raw HTML text and drops a link it would not follow; an image is a link to it', () => {
    const html = render('<script>alert(1)</script>\n\n<img src=x onerror=alert(1)>\n\n[click](javascript:alert(1)) ![logo](https://x.test/l.png)');
    assert.doesNotMatch(html, /<script|<img|href="javascript/, 'no element of the source\'s, no script link');
    assert.match(html, /&lt;script&gt;alert\(1\)&lt;\/script&gt;/);
    assert.match(html, /<a href="">click<\/a>/);
    assert.match(html, /<a href="https:\/\/x.test\/l.png">logo<\/a>/);
  });

  it('tells the trailers from the prose', () => {
    assert.deepEqual(parts(BODY).trailers, [['Fixes-issue', 'tinyactors:tinyactors-napi:7'], ['Co-Authored-By', 'Ann <ann@example.com>']]);
    assert.doesNotMatch(parts(BODY).prose, /Fixes-issue/);
    assert.deepEqual(parts('Why: the reason, in one line.').trailers, [], 'a body of one "Why:" line is prose');
    assert.deepEqual(parts('Signed-off-by: Ann <ann@example.com>').trailers, [['Signed-off-by', 'Ann <ann@example.com>']]);
  });

  it('a row\'s preview is the first block as plain text; a subject is one line, its code spans kept', () => {
    assert.equal(preview(BODY), 'Host.restore read the clock before the offset was set, so the first deadline after a restore came early by the snapshot\'s age.');
    assert.equal(preview('```\ncode first\n```\n\nThen *prose* & more.'), 'Then prose & more.');
    assert.equal(inline('fix(napi): `ticks_offset` & <b>'), 'fix(napi): <code>ticks_offset</code> &amp; &lt;b&gt;');
    assert.equal(inline('1. not a list'), '1. not a list');
    assert.equal(inline('# not a heading'), '# not a heading');
    assert.equal(inline('- not an item'), '- not an item');
    assert.equal(inline('Ann <ann@example.com>'), 'Ann ann@example.com', 'no mailto link: the host opens web links only');
  });
});

describe('what the repository browser draws', () => {
  const commit = { sha: 'b2aaaaaaaaaa', subject: 'fix(napi): a restored clock keeps its offset', body: BODY, author: 'ann',
                   at: '2026-11-02T12:00:00Z', url: 'https://github.com/tinyactors-dev/tinyactors-napi/commit/b2' };
  const m = { view: 'commits', repo: 'tinyactors-dev/tinyactors-napi', branch: 'fix/restore-clock', open: null, live: 'live',
              checkedAt: new Date(NOW - 2000).toISOString(), retryAt: null, commits: [commit], arrived: [] };

  it('a row: the subject, the start of the body, how long ago, never the author', () => {
    const row = view.commitRow(commit, { now: NOW });
    assert.match(row, /<span class="subject">fix\(napi\): a restored clock keeps its offset<\/span>/);
    assert.match(row, /<time datetime="2026-11-02T12:00:00Z"[^>]*>1 mo ago<\/time>/);
    assert.match(row, /<span class="preview">Host.restore read the clock before/);
    assert.doesNotMatch(row, /\bann\b/);
  });

  it('a commit whole: its body as Markdown, its trailers apart, its time, no author', () => {
    const html = view.detail({ ...m, open: commit.sha }, { now: NOW });
    assert.match(html, /<div class="markdown">[\s\S]*<table>/);
    assert.match(html, /<dt>Fixes-issue<\/dt><dd>tinyactors:tinyactors-napi:7<\/dd>/);
    assert.match(html, /<dt>Co-Authored-By<\/dt><dd>Ann &lt;ann@example.com&gt;<\/dd>/, 'a trailer as git wrote it');
    assert.match(html, /1 mo ago<\/time> · 2026-11-02 12:00 UTC · <span class="mono detail-sha"[^>]*>b2aaaaa<\/span>/);
    assert.match(html, /data-action="newer" disabled/);
    assert.doesNotMatch(html.replace(/<dd>Ann &lt;ann@example.com&gt;<\/dd>/, ''), /\bann\b/i, 'no author but the trailer\'s');
  });

  it('the header: a back button, the level you are at, the live state long and short', () => {
    const html = view.header(m, { now: NOW });
    assert.match(html, /<button class="back" data-action="up" aria-label="Back to branches"/);
    assert.match(html, /class="crumb mono here"[^>]*>fix\/restore-clock</);
    assert.match(html, /<span class="live-text">Live · checked just now<\/span><span class="live-short" aria-hidden="true">Live<\/span>/);
    const down = view.header({ ...m, live: 'unavailable', retryAt: NOW + 30_000 }, { now: NOW });
    assert.match(down, /GitHub did not answer · again in 30 s.*Retry in 30 s/);
    assert.doesNotMatch(view.header({ ...m, view: 'repos', repos: [] }, { now: NOW }), /class="back"/);
  });

  it('ages are relative, however old', () => {
    const at = (seconds) => view.ago(new Date(NOW - seconds * 1000).toISOString(), NOW);
    assert.deepEqual([at(10), at(600), at(7200), at(86400 * 3), at(86400 * 40), at(86400 * 800)],
      ['just now', '10 min ago', '2 h ago', '3 d ago', '1 mo ago', '2 y ago']);
  });

  it('branches: the four most recent, the rest behind See more, a filter from nine', () => {
    const branches = Array.from({ length: 10 }, (_, i) => ({ name: `b${i}`, sha: `s${i}`, message: `m${i}`, at: '2026-12-01T00:00:00Z' }));
    const b = { view: 'branches', branches, defaultBranch: 'b0', total: 12, showAll: false, branchFilter: '' };
    const closed = view.branches(b, { now: NOW });
    assert.equal(closed.match(/class="tile tile--branch"/g).length, 4);
    assert.match(closed, /See more \(6\)/);
    const open = view.branches({ ...b, showAll: true, branchFilter: 'b9' }, { now: NOW });
    assert.match(open, /id="branch-filter"/);
    assert.equal(open.match(/class="tile tile--branch"/g).length, 5, 'four and the one the filter matches');
    assert.match(open, /The 10 most recently committed of 12/);
  });
});
