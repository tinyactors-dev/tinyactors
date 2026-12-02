import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { compile, createWorld, report, rerun } from './simulation.mjs';
import { replayReminders } from './replay.mjs';
import { connections, message, readCharts } from './system.mjs';

const sources = await readCharts(name => readFileSync(new URL(name, import.meta.url), 'utf8'));
const compiled = compile(sources);

async function run(actions) {
  const world = await createWorld(compiled);
  try {
    await actions(world);
    return world.snapshot();
  } finally {
    world.close();
  }
}

try {
  const initial = await run(async () => {});
  assert.deepEqual(initial.property, { status: 'waiting' });
  assert.throws(() => message('notice.delivered', { recipient: 'Support Staff', day: 0 }), /requires run/);
  const observed = await createWorld(compiled);
  try {
    assert.deepEqual(await observed.inspect(), { scheduler: 'enabled', monitor: 'idle', delivery: 'ready', property: 'waiting' });
    await observed.advance(1);
    assert.equal((await observed.inspect()).monitor, 'running');
    await observed.advance(2);
    assert.equal((await observed.inspect()).property, 'holding');
    await observed.toggleScheduler();
    assert.equal((await observed.inspect()).scheduler, 'paused');
    for (const event of observed.snapshot().messages.filter(event => event.from !== event.to)) {
      assert.ok(connections.some(([from, to]) => from === event.from && to === event.to));
    }
  } finally {
    observed.close();
  }

  const normal = await run(async world => {
    await world.advance(3);
    await world.navigate(report);
    world.closeBrowser();
    await world.openBrowser();
  });
  assert.equal(normal.runs.length, 1);
  assert.equal(normal.notices.shared.length, 1);
  assert.deepEqual(normal.property, { status: 'holding' });
  assert.deepEqual(normal.activity.filter(entry => entry.service === 'HTTP').map(entry => entry.message),
    ['GET /monitor', 'GET /monitor/report', 'GET /monitor/report']);

  const overlap = await run(async world => {
    await world.advance(1);
    await world.navigate(rerun);
    world.closeBrowser();
    await world.openBrowser();
    await world.advance(2);
  });
  assert.equal(overlap.runs.length, 1);
  assert.equal(overlap.notices.shared.length, 1);
  assert.equal(overlap.activity.filter(entry => entry.message.includes('still in progress')).length, 2);

  const duplicate = await replayReminders(compiled, false);
  assert.deepEqual(duplicate, await replayReminders(compiled, false));
  assert.deepEqual(duplicate.runs.map(run => run.origin), ['scheduled', 'browser', 'browser']);
  assert.deepEqual(duplicate.notices.shared.map(mail => mail.run), [1, 2, 3]);
  assert.deepEqual(duplicate.notices.staff.map(mail => mail.run), [1]);
  assert.deepEqual(duplicate.property, {
    status: 'failed', recipient: 'Support Staff', run: 2, time: duplicate.notices.shared[1].time,
  });
  assert.equal(duplicate.activity.filter(entry => entry.service === 'Property check').length, 1);

  const fixed = await replayReminders(compiled, true);
  assert.deepEqual(fixed, await replayReminders(compiled, true));
  assert.deepEqual(fixed.runs, duplicate.runs);
  assert.deepEqual(fixed.notices.staff, duplicate.notices.staff);
  assert.deepEqual(fixed.notices.shared, duplicate.notices.shared.slice(0, 1));
  assert.deepEqual(fixed.property, { status: 'holding' });
  assert.deepEqual(fixed.deliveryDecisions.filter(decision => decision.recipient === 'shared'), [
    { recipient: 'shared', run: 1, day: 0, previousDay: null, approved: true },
    { recipient: 'shared', run: 2, day: 0, previousDay: 0, approved: false },
    { recipient: 'shared', run: 3, day: 0, previousDay: 0, approved: false },
  ]);
  assert.deepEqual(fixed.activity.filter(event => event.service === 'HTTP'), duplicate.activity.filter(event => event.service === 'HTTP'));
  assert.deepEqual(fixed.activity.filter(event => event.message.startsWith('Skipped delivery to Support Staff')).map(event => event.run), [2, 3]);

  const fixedTomorrow = await createWorld(compiled, { useMailboxPolicy: true });
  try {
    await fixedTomorrow.advance(1443);
    const nextDay = fixedTomorrow.snapshot();
    assert.equal(nextDay.notices.shared.length, 2);
    assert.deepEqual(nextDay.property, { status: 'holding' });
  } finally {
    fixedTomorrow.close();
  }

  const tomorrow = await run(async world => {
    world.closeBrowser();
    await world.advance(1443);
  });
  assert.equal(tomorrow.browser.open, false);
  assert.equal(tomorrow.notices.staff.length, 2);
  assert.equal(tomorrow.notices.shared.length, 2);
  assert.deepEqual(tomorrow.property, { status: 'holding' });

  const tabs = await run(async world => {
    await world.navigate(report);
    await world.newTab();
    await world.navigate(rerun);
    await world.traverse(-1);
    assert.equal(world.snapshot().browser.path, '/monitor');
    await world.traverse(1);
    assert.equal(world.snapshot().browser.path, rerun);
    await world.selectTab(1);
    assert.equal(world.snapshot().browser.path, report);
    world.closeBrowser();
    await world.openBrowser();
    await world.advance(2);
    await world.selectTab(2);
    await world.advance(2);
  });
  assert.equal(tabs.notices.shared.length, 2);
  assert.equal(tabs.browser.tabs.length, 2);

  const linked = await run(async world => {
    await world.toggleScheduler();
    world.toggleSharedStaffRecord();
    await world.advance(3);
    assert.equal(world.snapshot().runs.length, 0);
    await world.runSchedule();
    await world.advance(2);
    await world.toggleScheduler();
    await world.runSchedule();
    await world.advance(2);
  });
  assert.deepEqual(linked.notices.shared.map(mail => mail.run), [1]);
  assert.deepEqual(linked.property, { status: 'holding' });
  assert.ok(linked.activity.some(entry => entry.run === 2 && entry.message === 'Support Staff already received a reminder today.'));

  console.log('Reopening the report view leaves one reminder in each inbox.');
  console.log('An overlapping rerun is blocked. Reopening its page later starts a new run.');
  console.log('Repeating the same browser actions delivers the same three shared reminders.');
  console.log('With the mailbox rule, the same three reports finish and Support Staff receives one reminder.');
} finally {
  compiled.close();
}
