import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { compare, compile, onlySendsWithAccess, run, sequences } from './compare.mjs';

const chart = compile(readFileSync(new URL('./export.scxml', import.meta.url), 'utf8'));
try {
  const withRevocationFirst = await compare(chart, true);
  assert.deepEqual(withRevocationFirst.map(result => result.outcome), ['requested', 'canceled']);
  assert.equal(onlySendsWithAccess(withRevocationFirst[0]), false);
  assert.equal(onlySendsWithAccess(withRevocationFirst[1]), true);
  console.log('Access revoked first: current version requests delivery, new version cancels the export.');

  const withRetryFirst = await compare(chart, false);
  assert.deepEqual(withRetryFirst.map(result => result.outcome), ['requested', 'requested']);
  assert.ok(withRetryFirst.every(onlySendsWithAccess));
  console.log('Retry finished first: both versions request delivery while access is still active.');

  const cases = sequences(4);
  for (const events of cases) {
    const result = await run(chart, events, true);
    assert.ok(onlySendsWithAccess(result), JSON.stringify(events));
  }
  console.log(`${cases.length} event sequences: the new version only requests delivery while access is active.`);
} finally {
  chart.close();
}
