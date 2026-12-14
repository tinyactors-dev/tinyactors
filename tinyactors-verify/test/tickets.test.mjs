import test from 'node:test';
import assert from 'node:assert/strict';
import { loadWorld } from '../src/world.mjs';
import { runEpisode, divergence } from '../src/episode.mjs';

const load = file => loadWorld(new URL('../worlds/tickets/' + file, import.meta.url).pathname);

test('one booking, one museum ticket even after a lost receipt', async () => {
  const broken = await load('broken.xml');
  const fixed = await load('world.xml');
  const settings = { seed: 8, horizon: 10_000 };
  const duplicate = await runEpisode(broken, settings);
  assert.deepEqual(duplicate.journal.map(entry => entry.value), [
    { event: 'ticket.collect', data: { booking: 'M123' } }, 'lose', 'deliver',
  ]);
  assert.equal(duplicate.finding?.promise, 'single-ticket');
  assert.equal(duplicate.finding.key, 'M123');
  assert.match(duplicate.finding.message, /printer jobs M123-1, M123-2/);
  assert.equal(await divergence(broken, duplicate, settings), null);

  // Replay exactly the choices that broke the first kiosk. Confirm the
  // second request reached the printer and got a receipt without printing.
  const replay = await runEpisode(fixed, { ...settings, journal: duplicate.journal });
  assert.equal(replay.diverged, 0);
  assert.equal(replay.finding, null);
  const prints = replay.steps.filter(s => s.chart === 'printer' && s.event?.name === 'ticket.print');
  assert.equal(prints.length, 2);
  assert.deepEqual(prints.flatMap(s => s.assigned?.tickets ?? []), ['M123']);
  assert.ok(replay.steps.some(s => s.chart === 'kiosk' && s.entered.includes('complete')));
  assert.ok(replay.steps.some(s => s.chart === 'single-ticket' && s.event?.name === 'tickets.changed'));
});
