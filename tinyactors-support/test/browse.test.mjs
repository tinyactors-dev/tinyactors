// The repository browser's reads (lib/browse.mjs) against the stand-in
// GitHub on a clock of the test's: an answer kept while it is fresh and
// shared by callers asking at once, a branch's commits asked again with the
// last ETag (GitHub's 304 costs no rate limit), and GitHub not asked again
// before the time it said after a failure.

import assert from 'node:assert/strict';
import { describe, it } from 'node:test';
import { Browser } from '../lib/browse.mjs';
import { FakeGitHub } from '../lib/processors/standins.mjs';

function setup() {
  const github = new FakeGitHub();
  const asked = [];
  let now = Date.UTC(2026, 11, 5);
  const browser = new Browser({ github: (event, data) => { asked.push({ event, etag: data.etag ?? null }); return github.processor(event, data); },
                                now: () => now });
  return { github, asked, browser, pass: (ms) => { now += ms; } };
}
const napi = 'tinyactors-dev/tinyactors-napi';

describe('the repository browser\'s reads', () => {
  it('keeps each answer while it is fresh, and callers asking at once share one request', async () => {
    const { asked, browser, pass } = setup();
    const [a, b] = await Promise.all([browser.repositories(null), browser.repositories(null)]);
    assert.deepEqual(a, b);
    await browser.branches(napi, null);
    await browser.branches(napi, null);
    assert.deepEqual(asked.map((q) => q.event), ['repos.browse', 'branches.list'], 'one request each');
    pass(10_001);
    await browser.branches(napi, null);
    assert.equal(asked.filter((q) => q.event === 'branches.list').length, 2, 'a stale answer is asked for again');
    assert.equal(asked.filter((q) => q.event === 'repos.browse').length, 1, 'the repositories are kept a minute');
  });

  it('asks for a branch\'s commits with the last ETag, and a 304 keeps what it had', async () => {
    const { github, asked, browser, pass } = setup();
    const first = await browser.commits(napi, 'main', null, null);
    assert.deepEqual(first.commits.map((c) => c.sha), ['c2', 'c1']);
    assert.equal(first.pollAfter, 3);
    pass(3001);
    const same = await browser.commits(napi, 'main', 'c2', null);
    assert.deepEqual(same.commits, []);
    const etags = asked.filter((q) => q.event === 'commits.list').map((q) => q.etag);
    assert.equal(etags[0], null);
    assert.ok(etags[1], 'the second ask names the first answer\'s ETag');
    assert.ok(Date.parse(same.checkedAt) > Date.parse(first.checkedAt), 'a 304 is a check too');
    github.commit(1002, 'c3', 'fix(napi): a third');
    const kept = await browser.commits(napi, 'main', 'c2', null);
    assert.deepEqual(kept.commits, [], 'nothing new until the answer goes stale');
    pass(3001);
    assert.deepEqual((await browser.commits(napi, 'main', 'c2', null)).commits.map((c) => c.sha), ['c3']);
  });

  it('after GitHub failed, waits the time it said before asking again', async () => {
    const { github, asked, browser, pass } = setup();
    github.faults['commits.list'] = 1;
    const failed = await browser.commits(napi, 'main', null, null);
    assert.deepEqual([failed.answer, failed.retryAfter], ['failed', 120]);
    pass(60_000);
    assert.equal((await browser.commits(napi, 'main', null, null)).answer, 'failed', 'kept for its 120 s');
    assert.equal(asked.filter((q) => q.event === 'commits.list').length, 1);
    pass(60_001);
    assert.deepEqual((await browser.commits(napi, 'main', null, null)).commits.map((c) => c.sha), ['c2', 'c1']);
  });
});
