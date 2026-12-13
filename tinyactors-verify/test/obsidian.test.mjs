// The Obsidian world, through src/: the plugin's and the server's charts
// unchanged, with the world processors, the writers taken over by the test
// (their own pace off), and the two bugs fuzz found, now fixed, replayed.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

const world = await loadWorld(new URL('../worlds/obsidian/', import.meta.url).pathname);
for (const driver of world.drivers) if (driver.chart === 'writer') driver.params = { ...driver.params, drives: false };

async function start(journal = null) {
  const s = await Simulation.start(world, { seed: 1, journal });
  const act = (device, action, slug) => s.host.actor(`${device}.writer`).send('act', { action, slug });
  const vars = async (name) => (await s.host.actor(name).context()).variables;
  const findings = async () => (await vars('episode')).findings;
  return { s, act, vars, findings };
}

test('posts published from the phone go live at the revisions pressed, and the site keeps each', async () => {
  const { s, act, vars, findings } = await start();
  act('phone', 'write', 'orders');
  act('phone', 'publish', 'orders');
  await s.advance(120_000);
  act('phone', 'write', 'payments');
  act('phone', 'publish', 'payments');
  await s.advance(600_000);
  const { live, main } = await vars('site');
  assert.ok(live.orders && live.payments, 'the first post is still on the site after the second');
  assert.deepEqual(main.filter((c) => c.by === 'press').map((c) => Object.keys(c.files)), [['orders'], ['payments']], 'a commit a post, each only its own');
  assert.deepEqual((await vars('phone.writer')).running, {}, 'both publications ended');
  assert.deepEqual(await findings(), []);
  s.close();
});

// Found by fuzz, fixed in post.scxml: the same note, synced to both
// devices, published from each at once. The second publish was answered
// 422 "a build ... is running", which the plugin takes as final, so that
// writer was told it failed and the revision went live a moment later. A
// publish of the revision being built now answers `publishing`.
test('fuzz finding fixed: a second device publishing the same revision is told published, not failed', async () => {
  const { s, act, findings, vars } = await start();
  act('phone', 'write', 'orders');
  await s.advance(90_000);   // Obsidian Sync brings the note to the desktop
  act('desktop', 'publish', 'orders');
  act('phone', 'publish', 'orders');
  await s.advance(600_000);
  assert.deepEqual(await findings(), []);
  for (const device of ['phone', 'desktop']) assert.deepEqual((await vars(`${device}.writer`)).running, {}, `${device}'s publication ended`);
  assert.ok((await vars('site')).live.orders, 'the revision is live');
  s.close();
});

// Found by fuzz, fixed in publication.scxml: a draft save answered late
// (the phone's network slow), then the publish dropped. The late 200 to
// the old draft save arrived while the publish was in flight and read as
// the publish's answer, so the writer was told the post was live with no
// build. An answer to another step's request is now dropped.
test('fuzz finding fixed: a late answer to an earlier draft save is not taken as the publish\'s', async () => {
  const q = (condition) => `link phone.http ${condition}`;
  const { s, act, findings, vars } = await start([
    { question: q('slow'), value: 'late' },        // the draft, answered 120 s later
    { question: q('lossy'), value: 'deliver' },    // the draft again, after the plugin's 60 s timeout
    { question: q('lossy'), value: 'drop' },       // the publish, lost on the way
  ]);
  await s.apply('link.condition', { link: 'phone.http', condition: 'slow' });
  act('phone', 'write', 'orders');
  act('phone', 'publish', 'orders');
  await s.advance(1_000);
  await s.apply('link.condition', { link: 'phone.http', condition: 'lossy' });
  await s.advance(130_000);
  assert.deepEqual(await findings(), []);
  assert.deepEqual((await vars('phone.writer')).running, {}, 'the publication ended');
  s.close();
});

// A catalog write carries a whole post, more than the trace's default
// value limit: its request must still read as the event and its sender.
test('a run is explained with every request named by its event and sender', async () => {
  const { runEpisode } = await import('../src/episode.mjs');
  const { explain } = await import('../src/explain.mjs');
  const { readFileSync } = await import('node:fs');
  const full = await loadWorld(new URL('../worlds/obsidian/', import.meta.url).pathname);
  // a run fuzz once kept: both devices publish payments
  const record = JSON.parse(readFileSync(new URL('./runs/two-devices-publish.json', import.meta.url), 'utf8'));
  const run = await runEpisode(full, { seed: record.seed, journal: record.journal, horizon: record.horizon });
  // no finding since the fix: explain what the site's last step depends on
  const cause = run.steps.findLast((step) => run.actors.get(step.actor)?.name === 'site').id;
  const lines = explain({ ...run, finding: { cause } });
  assert.ok(lines.some((l) => /link catalog took ledger\.append from post\.payments/.test(l)), lines.join('\n'));
  assert.deepEqual(lines.filter((l) => /undefined|cut short/.test(l)), []);
});
