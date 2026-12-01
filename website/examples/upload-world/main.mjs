import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { canApply, compile, filename, simulate } from './world.mjs';

const compiled = compile(readFileSync(new URL('./upload.scxml', import.meta.url), 'utf8'));
try {
  const inputs = ['upload', 'wait', 'start', 'finish'];
  const run = await simulate(compiled, inputs);
  assert.deepEqual(run, await simulate(compiled, inputs));
  const [, queued, waited, pickedUp, done] = run;
  assert.equal(waited.time - queued.time, 5000);
  assert.deepEqual(waited.world, queued.world);
  assert.deepEqual(waited.world.queue, [{ file: filename }]);
  assert.equal(waited.world.browser, 'processing');
  assert.equal(pickedUp.world.queue.length, 0);
  assert.equal(pickedUp.world.worker, 'working');
  assert.equal(done.world.browser, 'ready');
  assert.equal(done.world.photo.status, 'ready');

  const failureInputs = ['upload', 'start', 'fail'];
  const failure = await simulate(compiled, failureInputs);
  assert.deepEqual(failure, await simulate(compiled, failureInputs));
  const failed = failure.at(-1).world;
  assert.equal(failed.browser, 'failed');
  assert.equal(failed.photo.status, 'failed');
  assert.equal(failed.queue.length, 0);
  assert.equal(canApply(failed, 'upload'), false);
  await assert.rejects(simulate(compiled, ['start']), /Input cannot run/);

  console.log('The photo stays queued while the wait advances the simulated clock.');
  console.log('The worker takes the queued job, finishes, and the photo appears in the browser.');
  console.log('Replaying the same inputs produces the same trace. A worker failure updates the browser and database.');
} finally {
  compiled.close();
}
