import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Snapshots } from '../src/snapshots.mjs';

test('only the requested actor can answer and a refresh requires a new reading', async () => {
  const queue = new Snapshots();
  const waiting = queue.poll();
  const first = queue.request('support/1');
  assert.equal(first, queue.request('support/1'));
  const { requests: [q] } = await waiting;
  assert.equal(queue.receive({ ...q, actor: 'support/2', variables: {} }).accepted, false);
  queue.receive({ ...q, variables: { posts: 5 }, configuration: ['published'] });
  assert.equal((await first).variables.posts,5);
  const second = queue.request('support/1');
  assert.equal(queue.receive({ ...q, variables: { posts: 10 } }).accepted,false);
  queue.close();
  assert.ok((await second).error);
});

test('unavailable sources time out and leave no pending requests', async () => {
  const queue = new Snapshots({ timeout: 10, idle: 5 });
  assert.deepEqual(await queue.poll(),{requests:[]});
  assert.ok((await queue.request('support/3')).error);
  assert.equal(queue.pending.size,0);
});
