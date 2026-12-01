import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { compile, simulate } from './world.mjs';

const compiled = compile(readFileSync(new URL('./upload.scxml', import.meta.url), 'utf8'));
const failure = ['upload', 'start', 'fail'];
try {
  const original = await simulate(compiled, failure, false);
  assert.deepEqual(original, await simulate(compiled, failure, false));
  assert.equal(original[1].world.queue[0].attempt, 1);
  assert.equal(original[2].world.queue.length, 0);
  assert.equal(original[3].world.browser, 'processing');
  assert.equal(original[3].world.photo.status, 'processing');
  assert.equal(original[3].world.worker.status, 'failed');
  const waited = await simulate(compiled, [...failure, 'wait'], false);
  assert.equal(waited[4].time - waited[3].time, 5000);
  assert.deepEqual(waited[4].world, waited[3].world);
  console.log('The worker failed. The queue is empty and the browser still says Processing.');

  const retried = await simulate(compiled, [...failure, 'start', 'finish'], true);
  assert.deepEqual(original.slice(0, 3), retried.slice(0, 3));
  assert.equal(retried[3].world.queue[0].attempt, 2);
  assert.equal(retried[5].world.browser, 'ready');
  assert.equal(retried[5].world.photo.status, 'ready');
  console.log('Replay with the retry rule. Attempt 2 is queued, then the photo appears.');

  const failedAgain = await simulate(compiled, [...failure, 'start', 'fail'], true);
  assert.equal(failedAgain[5].world.queue.length, 0);
  assert.equal(failedAgain[5].world.browser, 'failed');
  assert.equal(failedAgain[5].world.photo.status, 'failed');
  await assert.rejects(simulate(compiled, ['start'], false), /Input cannot run/);
  console.log('A second failure updates the browser and database. The job does not retry again.');
} finally {
  compiled.close();
}
