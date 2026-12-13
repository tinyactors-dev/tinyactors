import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Support } from '../lib/host.mjs';
import { pollSnapshots, startSnapshots } from '../lib/verify-snapshots.mjs';

const endpoint = 'https://example.invalid/live/snapshots';
async function read(host, requests) {
  const replies = [];
  await pollSnapshots(host, endpoint, new AbortController().signal, async (url, options) => {
    assert.equal(url, endpoint);
    assert.equal(options.redirect, 'error');
    assert.ok(options.signal instanceof AbortSignal);
    if (!options.method) return Response.json({ requests });
    assert.equal(options.method, 'POST');
    replies.push(JSON.parse(options.body));
    return new Response();
  });
  return replies;
}

test('live snapshots read a resident tracker and refuse auth and foreign sessions', async () => {
  const s = new Support({ processors: {} });
  try {
    const tracker = 'support/' + s.host.actor('tracker').id;
    const auth = 'support/' + s.host.actor('auth').id;
    const [ok, denied, missing, ...extra] = await read(s.host, [tracker, auth, 'support/999999', 'other/1', 'support/0', 'support/1e1'].map((actor, id) => ({ id, actor })));
    assert.equal(ok.actor, tracker);
    assert.deepEqual(ok.variables, { repositories: 0, starting: 0 });
    assert.ok(ok.configuration.includes('running'));
    assert.deepEqual(denied, { id: 1, actor: auth, error: 'Snapshot unavailable' });
    assert.equal(missing.error, denied.error);
    assert.deepEqual(extra, []);
  } finally { await s.close(); }
});

test('return only approved issue numbers, counts, states and published revisions', async () => {
  const host = {
    actorGet: async ({ session }) => ({ chart: session === 1n ? 'issue' : 'post' }),
    actorState: async () => ({ value: 'ready' }),
    actorContext: async () => ({ variables: { n: 4, count: 3, state: 'fixed', title: 'private', reporters: ['private'],
      files: { private: 'private' }, p: { state: 'draft', slug: 'private', markdown: 'private', revision: 'private' } } }),
  };
  const requests = [{ actor: 'support/1', id: 'a' }, { actor: 'support/2', id: 'b' }];
  const [issue, post] = await read(host, requests);
  assert.deepEqual(issue.variables, { n: 4, reports: 3, files: 1, state: 'fixed' });
  assert.deepEqual(post.variables, { state: 'draft', waiting: 0 });
  host.actorContext = async () => ({ variables: { p: { state: 'published', slug: 'news', publishedRevision: 'a'.repeat(16) } } });
  assert.equal((await read(host, [requests[1]]))[0].variables.slug, 'news');
});

test('snapshots stay disabled without the same private peer and reject unbounded batches', async () => {
  const log = () => {};
  assert.equal(startSnapshots({}, endpoint, undefined, log), undefined);
  assert.equal(startSnapshots({}, 'https://different.invalid/traces', endpoint, log), undefined);
  assert.equal(startSnapshots({}, 'http://example.invalid/traces', 'http://example.invalid/snapshots', log), undefined);
  await assert.rejects(read({}, Array(9).fill({})), /invalid batch/);
  await assert.rejects(read({}, [{ id: 'a'.repeat(16384) }]), /oversized poll/);
});
