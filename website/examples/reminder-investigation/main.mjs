import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { compile, createWorld, report, rerun } from './simulation.mjs';

const compiled = compile(readFileSync(new URL('./reminders.scxml', import.meta.url), 'utf8'));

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
  const normal = await run(async world => {
    await world.advance(3);
    await world.navigate(report);
    world.closeBrowser();
    await world.openBrowser();
  });
  assert.equal(normal.runs.length, 1);
  assert.equal(normal.notices.shared.length, 1);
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

  const repeat = async world => {
    await world.advance(3);
    await world.navigate(rerun);
    await world.advance(2);
    world.closeBrowser();
    await world.openBrowser();
    await world.advance(2);
  };
  const duplicate = await run(repeat);
  assert.deepEqual(duplicate, await run(repeat));
  assert.deepEqual(duplicate.runs.map(run => run.origin), ['scheduled', 'browser', 'browser']);
  assert.deepEqual(duplicate.notices.shared.map(mail => mail.run), [1, 2, 3]);
  assert.deepEqual(duplicate.notices.staff.map(mail => mail.run), [1]);

  const tomorrow = await run(async world => {
    world.closeBrowser();
    await world.advance(1443);
  });
  assert.equal(tomorrow.browser.open, false);
  assert.equal(tomorrow.notices.staff.length, 2);
  assert.equal(tomorrow.notices.shared.length, 2);

  console.log('Reopening the report view leaves one reminder in each inbox.');
  console.log('An overlapping rerun is blocked. Reopening its page later starts a new run.');
  console.log('Repeating the same browser actions delivers the same three shared reminders.');
} finally {
  compiled.close();
}
