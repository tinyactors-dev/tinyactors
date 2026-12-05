// The repository browser's behaviour (lib/app/source/repositories/machine.js),
// run in node: the chart the app runs, its `call` the server's own tools
// through the gateway (the stand-in GitHub), its clock a SimulatedClock the
// test moves on. Every poll, pause and retry is seen as it happens, with no
// browser. What the app draws is test/repositories-view.test.mjs; how it
// looks, mise run screenshots.

import assert from 'node:assert/strict';
import { after, before, describe, it } from 'node:test';
import { SimulatedClock, createActor, fromPromise, waitFor } from 'xstate';
import { stack } from './stack.mjs';
import { toolResult } from '../lib/http.mjs';
import { FALLBACK_MS, POLL_MS, repositoriesMachine, shown } from '../lib/app/source/repositories/machine.js';

const napi = 'tinyactors-dev/tinyactors-napi';

describe('the repository browser\'s chart', () => {
  let s;
  before(async () => { s = await stack(); });
  after(async () => { await s?.support.close(); });

  // the chart on a simulated clock, its calls answered by the server and recorded
  function browse({ hidden = false } = {}) {
    const clock = new SimulatedClock();
    clock.set(Date.UTC(2026, 11, 5, 12));
    const calls = [];
    const host = async (name, args) => {
      const result = await toolResult(s.gateway, null, name, args);
      await s.idle();
      return result;
    };
    const call = fromPromise(async ({ input: { name, args } }) => {
      calls.push({ name, args });
      const result = await host(name, args);
      const data = result.structuredContent ?? {};
      const text = result.content?.find((c) => c.type === 'text')?.text ?? '';
      return { data, text, refused: !!result.isError || ['refused', 'failed'].includes(data.answer) };
    });
    const actor = createActor(repositoriesMachine.provide({ actors: { call } }), { clock, input: { hidden, now: () => clock.now() } });
    actor.start();
    const until = (predicate) => waitFor(actor, (snapshot) => predicate(shown(snapshot), snapshot), { timeout: 5000 });
    // the clock moved on, and whatever that started answered
    const pass = async (ms) => { clock.increment(ms); await new Promise((resolve) => setTimeout(resolve, 20)); };
    return { actor, clock, calls, host, until, pass, m: () => shown(actor.getSnapshot()) };
  }
  const named = (calls, name) => calls.filter((c) => c.name === name);

  it('goes from the repositories to a branch\'s commits, and a commit pushed meanwhile arrives on top', async () => {
    const b = browse();
    b.actor.send({ type: 'START' });
    const repos = (await b.until((m) => m.repos)).context.repos;
    assert.equal(repos[0].repo, napi, 'the most recently pushed first');

    b.actor.send({ type: 'OPEN_REPO', repo: napi });
    await b.until((m, snap) => snap.matches({ view: { branches: 'shown' } }));
    assert.deepEqual(b.m().branches.map((x) => x.name).slice(0, 4), ['feat/ask-timeout', 'fix/restore-clock', 'main', 'docs/capacity'],
      'the four most recently committed first');
    b.actor.send({ type: 'SEE_MORE' });
    assert.equal(b.m().showAll, true);
    b.actor.send({ type: 'FILTER', text: 'spike' });
    assert.equal(b.m().branchFilter, 'spike');
    b.actor.send({ type: 'SEE_LESS' });
    assert.deepEqual([b.m().showAll, b.m().branchFilter], [false, '']);

    s.github.push(1002, 'feat/watch', 'w1', 'feat(napi): the first', '2026-12-05T10:00:00Z');
    b.actor.send({ type: 'OPEN_BRANCH', repo: napi, branch: 'feat/watch' });
    await b.until((m) => m.live === 'live');
    assert.deepEqual(b.m().commits.map((c) => c.sha), ['w1']);
    assert.deepEqual(b.m().arrived, [], 'the first answer arrives all at once, unmarked');

    s.github.push(1002, 'feat/watch', 'w2', 'feat(napi): the second\n\nWith a body.', '2026-12-05T11:00:00Z');
    s.gateway.browse.cache.clear();
    await b.pass(POLL_MS - 1);
    assert.equal(named(b.calls, 'list_commits').length, 1, 'not before the poll');
    await b.pass(1);
    await b.until((m) => m.commits.length === 2);
    assert.deepEqual(b.m().commits.map((c) => c.sha), ['w2', 'w1']);
    assert.deepEqual(b.m().arrived, ['w2'], 'the new one is marked');
    assert.deepEqual(named(b.calls, 'list_commits').at(-1).args, { repo: napi, branch: 'feat/watch', since: 'w1' }, 'asked with since');
    assert.equal(b.m().commits[0].body, 'With a body.');

    b.actor.send({ type: 'UP' });
    await b.until((m, snap) => snap.matches({ view: { branches: 'shown' } }));
    const asked = named(b.calls, 'list_commits').length;
    await b.pass(POLL_MS * 4);
    assert.equal(named(b.calls, 'list_commits').length, asked, 'no poll after leaving the commits');
    b.actor.send({ type: 'UP' });
    assert.equal(b.m().view, 'repos');
    b.actor.stop();
  });

  it('"tail napi": the host\'s result opens the branch the server resolved, and the chart reads nothing for it', async () => {
    const b = browse();
    b.actor.send({ type: 'START' });
    b.actor.send({ type: 'TOOL_INPUT', args: { repo: 'napi' } });
    b.actor.send({ type: 'TOOL_RESULT', result: await b.host('list_commits', { repo: 'napi' }) });
    const m = b.m();
    assert.deepEqual([m.view, m.repo, m.branch, m.live], ['commits', napi, 'main', 'live']);
    assert.equal(named(b.calls, 'list_commits').length, 0, 'the host\'s result was used');
    await b.pass(FALLBACK_MS * 2);
    assert.equal(b.m().view, 'commits', 'the input\'s fallback does not come after a result');
    await b.pass(POLL_MS);
    await b.until(() => named(b.calls, 'list_commits').length === 1);
    assert.deepEqual(named(b.calls, 'list_commits')[0].args, { repo: napi, branch: 'main', since: m.commits[0].sha });
    b.actor.stop();
  });

  it('with no result from the host, goes where the tool\'s input points and reads for itself', async () => {
    const b = browse();
    b.actor.send({ type: 'TOOL_INPUT', args: { repo: napi, branch: 'fix/restore-clock' } });
    await b.pass(FALLBACK_MS - 1);
    assert.equal(b.m().view, 'repos');
    await b.pass(1);
    await b.until((m) => m.live === 'live');
    assert.deepEqual([b.m().view, b.m().branch, b.m().commits[0].sha], ['commits', 'fix/restore-clock', 'b2']);
    b.actor.stop();
  });

  it('asks nothing while hidden, and asks at once when shown again', async () => {
    const b = browse();
    b.actor.send({ type: 'OPEN_BRANCH', repo: napi, branch: 'main' });
    await b.until((m) => m.live === 'live');
    b.actor.send({ type: 'HIDDEN' });
    assert.equal(b.m().live, 'paused');
    const asked = named(b.calls, 'list_commits').length;
    await b.pass(POLL_MS * 10);
    assert.equal(named(b.calls, 'list_commits').length, asked, 'no poll while hidden');
    b.actor.send({ type: 'SHOWN' });
    await b.until(() => named(b.calls, 'list_commits').length === asked + 1);
    await b.until((m) => m.live === 'live');
    b.actor.stop();
  });

  it('opens hidden as paused, and reads once shown', async () => {
    const b = browse({ hidden: true });
    b.actor.send({ type: 'OPEN_BRANCH', repo: napi, branch: 'main' });
    assert.equal(b.m().live, 'paused');
    assert.equal(named(b.calls, 'list_commits').length, 0);
    b.actor.send({ type: 'SHOWN' });
    await b.until((m) => m.live === 'live');
    b.actor.stop();
  });

  it('when GitHub did not answer, asks again when it said, not before', async () => {
    const b = browse();
    s.gateway.browse.cache.clear();
    s.github.faults['commits.list'] = 1;
    b.actor.send({ type: 'OPEN_BRANCH', repo: napi, branch: 'feat/ask-timeout' });
    await b.until((m) => m.live === 'unavailable');
    assert.equal(b.m().retryAt, b.clock.now() + 120_000, 'the time GitHub gave');
    assert.match(b.m().commitsError, /GitHub did not answer/);
    s.gateway.browse.cache.clear();   // the server's 120 s pass too
    await b.pass(119_000);
    assert.equal(named(b.calls, 'list_commits').length, 1);
    await b.pass(1000);
    await b.until((m) => m.live === 'live');
    assert.equal(b.m().commits[0].sha, 'b1');
    b.actor.stop();
  });

  it('a branch that is not there is refused for good: no poll', async () => {
    const b = browse();
    b.actor.send({ type: 'OPEN_BRANCH', repo: napi, branch: 'no/such' });
    await b.until((m) => m.commitsError);
    assert.match(b.m().commitsError, /no branch no\/such/);
    await b.pass(POLL_MS * 3);
    assert.equal(named(b.calls, 'list_commits').length, 1);
    b.actor.stop();
  });

  it('a commit opens over the list; newer and older move along it; up closes it, then goes to the branches', async () => {
    s.github.push(1002, 'feat/read', 'r1', 'docs(napi): one', '2026-12-04T10:00:00Z');
    s.github.push(1002, 'feat/read', 'r2', 'docs(napi): two', '2026-12-04T11:00:00Z');
    const b = browse();
    b.actor.send({ type: 'OPEN_BRANCH', repo: napi, branch: 'feat/read' });
    await b.until((m) => m.commits?.length === 2);
    const [newest, next] = b.m().commits.map((c) => c.sha);
    b.actor.send({ type: 'OPEN_COMMIT', sha: newest });
    b.actor.send({ type: 'NEWER' });
    assert.equal(b.m().open, newest, 'nothing newer than the newest');
    b.actor.send({ type: 'OLDER' });
    assert.equal(b.m().open, next);
    b.actor.send({ type: 'UP' });
    assert.deepEqual([b.m().view, b.m().open], ['commits', null]);
    b.actor.send({ type: 'UP' });
    assert.equal(b.m().view, 'branches');
    await b.until((m, snap) => snap.matches({ view: { branches: 'shown' } }));
    b.actor.stop();
  });
});
