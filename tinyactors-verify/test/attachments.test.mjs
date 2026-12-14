// The attachments world: tinyactors-support's issue, upload and user charts
// on the "node" datamodel with the server's own modules, the agents, the
// world processors, the operator, and the promises of support's
// "Attachments" rules.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';
import { divergence, runEpisode } from '../src/episode.mjs';

const WORLD = fileURLToPath(new URL('../worlds/attachments/', import.meta.url));
const day = 24 * 3600 * 1000;

// The agents taken over by the test (their own pace off), each slot
// uploaded as the journal says.
async function start(journal = []) {
  const world = await loadWorld(WORLD);
  for (const driver of world.drivers) driver.params = { ...driver.params, pace: '99999999s' };
  const s = await Simulation.start(world, { seed: 1, journal });
  const seen = [];
  s.on('event', (e) => { if (e.type === 'observation' && ['received', 'attached', 'expired', 'deleted', 'served', 'told'].includes(e.kind)) seen.push([e.kind, e.key]); });
  const act = async (who, event, data) => { s.host.actor(who).send(event, data); await s.settle(); };
  const findings = async () => (await s.host.actor('episode').context()).variables.findings;
  const hours = async (n) => { for (let i = 0; i < n; i++) await s.advance(3_600_000); };
  return { s, seen, act, findings, hours };
}
const curl = (who, upload) => ({ question: `${who} curl`, value: { event: 'attachment.upload', data: {upload} } });

test('a file from someone who does not maintain the repository goes after 7 days; a maintainer\'s stays', async () => {
  const { s, seen, act, findings, hours } = await start([curl('ana', '1001.7.1'), curl('dario', '1001.7.2')]);
  await act('ana', 'attachment.attach', { file: 0 });
  await s.advance(60_000);
  await act('dario', 'attachment.attach', { file: 3 });
  await s.advance(60_000);
  assert.deepEqual(seen.filter(([kind]) => kind === 'attached').map(([, key]) => key), ['1001.7.1', '1001.7.2']);
  await hours(7 * 24 + 2);
  // The passive blob request and the catalog publication can arrive in either order.
  assert.deepEqual(seen.filter(([kind]) => kind === 'expired' || kind === 'deleted').sort(),
    [['deleted', 'issues/tinyactors/7/1001.7.1/checkout.png'], ['expired', '1001.7.1']], 'ana\'s, and only hers');
  assert.deepEqual(await findings(), []);
  s.close();
});

// Found by fuzz, fixed in issue.scxml: the catalog refused the file's
// `attached` record and the issue dropped it, so get_issue never listed a
// file the server had answered 201 for. It is written again now.
test('an upload answered 201 whose record the catalog refused is listed after the retry; nothing is lost', async () => {
  const { s, seen, act, findings, hours } = await start([curl('ana', '1001.7.1'), { question: 'link catalog failing', value: 'refuse' }]);
  await s.apply('link.condition', { link: 'catalog', condition: 'failing' });
  await act('ana', 'attachment.attach', { file: 2 });
  await s.advance(10_000);
  assert.deepEqual(seen.filter(([kind]) => kind === 'attached'), [], 'refused once');
  await s.apply('link.condition', { link: 'catalog', condition: 'up' });
  await s.advance(31_000);
  assert.deepEqual(seen.filter(([kind]) => kind === 'attached').map(([, key]) => key), ['1001.7.1']);
  await hours(25);
  assert.deepEqual(await findings(), []);
  s.close();
});

// The promise's monitor against a wrong store: a file still served after
// its expired record (the blob store keeps the bytes and the link) is a
// finding, which the store's own deletes otherwise prevent.
test('a file served after it expired is a finding', async () => {
  const { s, act, findings, hours } = await start([curl('ana', '1001.7.1')]);
  await act('ana', 'attachment.attach', { file: 0 });
  await s.advance(60_000);
  await hours(7 * 24 + 1);
  // the link the expired file would have, as a store that never deleted it would serve it
  s.host.actor('expired-never-served').send('served', { key: 'issues/tinyactors/7/1001.7.1/checkout.png' });
  await s.advance(1000);
  assert.deepEqual((await findings()).map((f) => [f.promise, f.key]), [['expired-never-served', 'ana']]);
  s.close();
});

// Determinism, checked: the charts on "node" run in the host's own engine,
// so every episode here is replayed from its seed and journal and must take
// the same steps with the same values.
test('every episode replays from its seed and journal', { timeout: 300_000 }, async () => {
  const world = await loadWorld(WORLD);
  for (const seed of [1, 2, 3]) {
    const run = await runEpisode(world, { seed, horizon: day });
    assert.ok(run.observations.some((o) => o.kind === 'attached'), `seed ${seed} attached something`);
    assert.equal(await divergence(world, run, { horizon: day }), null, `seed ${seed}`);
  }
});
