import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { checkCases, compare, compile, completion, failure, onlySendsWithAccess, revocation, run, sequences } from './compare.mjs';

const chart = compile(readFileSync(new URL('./export.scxml', import.meta.url), 'utf8'));
try {
  const withoutFailure = await run(chart, [completion], false);
  assert.deepEqual(withoutFailure.queue, []);
  assert.deepEqual(withoutFailure.requests, []);
  assert.deepEqual((await run(chart, [failure], false)).queue, [{ name: 'Customer list export', attempt: 2 }]);
  assert.equal((await run(chart, [failure, revocation], false)).queue.length, 1);
  assert.deepEqual((await run(chart, [failure, revocation], true)).queue, []);
  assert.deepEqual((await run(chart, [failure, completion], false)).queue, []);
  const withRevocationFirst = await compare(chart, true);
  assert.deepEqual(withRevocationFirst.map(result => result.outcome), ['requested', 'canceled']);
  assert.equal(onlySendsWithAccess(withRevocationFirst[0]), false);
  assert.equal(onlySendsWithAccess(withRevocationFirst[1]), true);
  const trace = await run(chart, [failure, revocation, completion], false, { trace: true });
  assert.deepEqual(trace.steps.map(step => step.state), ['preparing', 'retrying', 'retrying', 'requested']);
  assert.deepEqual(trace.steps.map(step => step.passed), [true, true, true, false]);
  console.log('Access revoked first: current version requests delivery, new version cancels the export.');

  const withRetryFirst = await compare(chart, false);
  assert.deepEqual(withRetryFirst.map(result => result.outcome), ['requested', 'requested']);
  assert.ok(withRetryFirst.every(onlySendsWithAccess));
  console.log('Retry finished first: both versions request delivery while access is still active.');

  const cases = sequences(4);
  for await (const { events, passed } of checkCases(chart, cases, true)) {
    assert.ok(passed, JSON.stringify(events));
  }
  console.log(`${cases.length} event sequences: the new version only requests delivery while access is active.`);
} finally {
  chart.close();
}
