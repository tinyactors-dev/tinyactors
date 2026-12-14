// The link and the chooser, through src/: each outcome of each condition,
// against a far end with state (a counter that answers its new count), so a
// lost answer is told from a request that never arrived.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

const WORLD = new URL('./worlds/link/', import.meta.url).pathname;
const world = await loadWorld(WORLD);

// condition: the link's; journal: the chooser's answers, in order (forced outcomes).
async function start({ condition = 'up', seed = 1, journal = null } = {}) {
  const s = await Simulation.start(world, { seed, journal });
  if (condition !== 'up') await s.apply('link.condition', { link: 'asker>counter', condition });
  const go = async (times = 1, data) => { for (let i = 0; i < times; i++) s.host.actor('asker').send('go', data); await s.settle(); };
  const seen = async () => ({ got: (await s.host.actor('asker').context()).variables.got, n: (await s.host.actor('counter').context()).variables.n });
  return { s, go, seen };
}
const forced = (condition, ...values) => ({ condition, journal: values.map((value) => ({ question: `link asker>counter ${condition}`, value })) });

test('up: the far end acts and its answer comes back; down: refused before it acts', async () => {
  let { s, go, seen } = await start();
  await go(2);
  assert.deepEqual(await seen(), { got: [1, 2], n: 2 });
  s.close();
  ({ s, go, seen } = await start({ condition: 'down' }));
  await go();
  assert.deepEqual(await seen(), { got: ['failed'], n: 0 });
  s.close();
});

test('lossy: a lost answer is lost after the far end acted; a dropped request never arrives', async () => {
  const { s, go, seen } = await start(forced('lossy', 'lose', 'drop', 'deliver'));
  await go(3);
  await s.advance(3600_000);
  assert.deepEqual(await seen(), { got: [2], n: 2 }, 'the first counted and was not heard, the second never counted, the third was heard');
  s.close();
});

test('failing, duplicating, slow and reordering', async () => {
  let { s, go, seen } = await start(forced('failing', 'refuse', 'deliver'));
  await go(2);
  assert.deepEqual(await seen(), { got: ['failed', 1], n: 1 });
  s.close();
  ({ s, go, seen } = await start(forced('duplicating', 'duplicate')));
  await go();
  assert.deepEqual(await seen(), { got: [1], n: 2 }, 'acted on twice, answered once');
  s.close();
  ({ s, go, seen } = await start(forced('slow', 'late')));
  await go();
  await s.advance(119_000);
  assert.deepEqual((await seen()).got, [], 'not before lateBy');
  await s.advance(1_000);
  assert.deepEqual(await seen(), { got: [1], n: 1 });
  s.close();
  ({ s, go, seen } = await start(forced('reordering', 'hold', 'deliver')));
  await go(2);
  assert.deepEqual(await seen(), { got: [2, 1], n: 2 }, 'the first answer after the second');
  s.close();
});

test('the chooser: a seed reproduces a run, another seed makes another, a journal replays it', async () => {
  const run = async (options) => {
    const { s, go, seen } = await start({ condition: 'lossy', ...options });
    await go(40);
    await s.advance(3600_000);
    const { made, diverged } = (await s.host.actor('chooser').context()).variables;
    const out = { seen: await seen(), made, diverged };
    s.close();
    return out;
  };
  const a = await run({ seed: 7 });
  assert.deepEqual(await run({ seed: 7 }), a, 'the same seed, the same answers and the same run');
  assert.notDeepEqual((await run({ seed: 8 })).made, a.made, 'another seed answers otherwise');
  assert.equal(new Set(a.made.map((m) => m.value)).size, 3, 'every lossy outcome sampled in 40 requests');
  const replayed = await run({ journal: a.made });
  assert.deepEqual(replayed.seen, a.seen, 'the journal replays the run');
  assert.equal(replayed.diverged, 0);
});

// The boundary monitors, which Verify spawns in every world.
async function findings(s) { return (await s.host.actor('episode').context()).variables.findings.map((f) => f.promise); }

test('an ask the far end took and never answered is a finding once its patience ran out', async () => {
  const { s, go } = await start();
  await go(1);
  await go(1, { event: 'swallow' });
  await s.advance(3599_000);
  assert.deepEqual(await findings(s), [], 'still within its patience');
  await s.advance(2_000);
  assert.deepEqual(await findings(s), ['answered'], 'the swallowed one, not the answered one');
  s.close();
});

test('an answer the far end may not give, and an error event reaching a chart, are findings', async () => {
  const strict = await loadWorld(WORLD);
  strict.processors[0].answers = { count: ['tallied'] };
  let s = await Simulation.start(strict);
  s.host.actor('asker').send('go');
  await s.settle();
  assert.deepEqual(await findings(s), ['answers']);
  s.close();
  const run = await start();
  s = run.s;
  await run.go(1);
  assert.deepEqual(await findings(s), [], 'counted is an answer count gives');
  s.host.actor('asker').send('boom');
  await s.settle();
  await run.go(1);
  assert.deepEqual(await findings(s), ['no-errors'], 'once per error');
  s.close();
});

test('a link of notifications: a request nothing answers is no finding, and one answered with an event is', async () => {
  const notices = await loadWorld(WORLD);
  notices.links[0].notifications = true;
  const s = await Simulation.start(notices);
  s.host.actor('asker').send('go', { event: 'swallow' });
  await s.settle();
  await s.advance(3601_000);
  assert.deepEqual(await findings(s), [], 'nobody waits for a notification');
  s.host.actor('asker').send('go');
  await s.settle();
  assert.deepEqual(await findings(s), ['answers'], 'the counter answered counted to a notification');
  assert.match(s.found[0].message, /carries notifications/);
  s.close();
});

test('two delayed replies carry the original send IDs even when the second arrives first', async t => {
  const { s, seen, go } = await start();
  t.after(() => s.close());
  s.host.actor('asker').send('pair');
  await s.settle();
  await s.advance(1_000);
  assert.deepEqual((await seen()).got, [[2, 2]]);
  await s.advance(1_000);
  assert.deepEqual((await seen()).got, [[2, 2], [1, 1]]);
  await go(1, { event: 'unavailable' });
  assert.deepEqual((await seen()).got.at(-1), 'failed');
});
