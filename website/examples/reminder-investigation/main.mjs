import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { compile, morning, scenarios, simulate } from './simulation.mjs';

const compiled = compile(readFileSync(new URL('./reminders.scxml', import.meta.url), 'utf8'));
try {
  const normal = (await simulate(compiled, morning)).at(-1);
  assert.deepEqual(normal.staff, [15240]);
  assert.deepEqual(normal.shared, [15240]);
  assert.deepEqual(normal.runs.map(run => [run.origin, run.start, run.finish]), [['scheduled', 15120, 15240]]);

  const overlap = (await simulate(compiled, scenarios.overlap)).at(-1);
  assert.deepEqual(overlap.staff, normal.staff);
  assert.deepEqual(overlap.shared, normal.shared);
  assert.deepEqual(overlap.report.map(entry => entry.action), ['scheduled', 'blocked']);

  const replay = await simulate(compiled, scenarios.reopen);
  assert.deepEqual(replay, await simulate(compiled, scenarios.reopen));
  const reopened = replay.at(-1);
  assert.deepEqual(reopened.staff, [15240]);
  assert.deepEqual(reopened.shared, [15240, 36360, 36367]);
  assert.deepEqual(reopened.runs.at(-1).delivery, {
    staff: { staffRecord: true, alreadySent: true },
    shared: { staffRecord: false, alreadySent: false },
  });
  assert.deepEqual(reopened.report.map(entry => entry.action), ['scheduled', 'reopened', 'staff-skipped', 'reopened', 'staff-skipped']);
  console.log('The overlapping request is blocked. Each inbox receives one reminder.');
  console.log('Reopening the finished report twice produces one staff reminder and three shared reminders.');
} finally {
  compiled.close();
}
