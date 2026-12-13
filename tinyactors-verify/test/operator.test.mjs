// The operator: a driver chart restarts, crashes, rebuilds or deploys an application
// through the `operator` processor, and only the application's host is
// touched; the world around it goes on.

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { runEpisode } from '../src/episode.mjs';
import { fuzz, report } from '../src/fuzz.mjs';
import { Simulation } from '../src/simulation.mjs';
import { loadWorld } from '../src/world.mjs';

const world = (file) => loadWorld(fileURLToPath(new URL(`./worlds/shop/${file}`, import.meta.url)));
const operator = (...values) => values.map((value) => ({ question: 'operator shop', value }));

async function started(file, journal) {
  const simulation = await Simulation.start(await world(file), { journal, fuzz: { horizon: 600_000 } });
  const events = [];
  simulation.on('event', (event) => events.push(event));
  const variables = async (name, system = simulation.system) => {
    const id = simulation.idOf(name, system);
    return id && (await simulation.hostOf(id).actorContext({ session: BigInt(id) })).variables;
  };
  return { simulation, events, variables };
}

test('a crash brings the application back as its last snapshot held it, while the world goes on', async () => {
  // the operator snapshots at 0, the customer pays at 1000, the shop crashes at 5000
  const { simulation, events, variables } = await started('restart.xml', operator('crash'));
  await simulation.advance(6000);
  const order = simulation.idOf('order', 'shop');
  assert.deepEqual(simulation.actors.get(order).configuration, ['open'], 'the order as the snapshot at 0 held it');
  assert.equal((await variables('order', 'shop')).attempts, 0);
  assert.equal((await variables('payments')).charges, 1, 'the payments service remembers the charge');

  const operation = events.find((e) => e.type === 'operator');
  assert.deepEqual([operation.action, operation.application, operation.at, operation.from], ['crash', 'shop', 5000, 0]);
  const chose = events.find((e) => e.id === operation.cause);
  assert.deepEqual([chose.chart, chose.event.name, chose.event.data.value], ['operator', 'chosen', 'crash']);
  // the order ended with its host and came back with the snapshot's states
  const ended = events.findIndex((e) => e.type === 'ended' && e.id === order);
  const back = events.findIndex((e) => e.type === 'actor' && e.id === order);
  assert.ok(ended >= 0 && back > ended);
  assert.deepEqual(events[back].configuration, ['open']);

  // the customer's timer, in the world, survived: it presses again at 31000
  await simulation.advance(26_000);
  assert.equal((await variables('payments')).charges, 2);
  const steps = events.filter((e) => e.type === 'step');
  assert.equal(new Set(steps.map((s) => s.id)).size, steps.length, 'a restarted host repeats no step id');
  const again = steps.find((s) => s.chart === 'order' && s.at === 31_000 && s.event?.name === 'checkout');
  assert.equal(steps.find((s) => s.id === again.cause).chart, 'impatient');
  simulation.close();
});

test('a crash restores the latest snapshot: an order that ended before it stays ended', async () => {
  // snapshot at 0 and 5000 (the order paid and ended at 1000), a crash at 10000
  const { simulation, events, variables } = await started('restart.xml', operator('snapshot', 'crash'));
  await simulation.advance(60_000);
  assert.equal(simulation.idOf('order', 'shop'), undefined, 'no order: the snapshot at 5000 had none');
  assert.equal((await variables('payments')).charges, 1);
  assert.equal(events.find((e) => e.type === 'operator' && e.action === 'crash').from, 5000);
  assert.ok(!events.some((e) => e.type === 'finding'));
  simulation.close();
});

test('a graceful restart loses nothing: the snapshot is taken as it stops', async () => {
  // snapshot at 0, paid at 1000, restarted at 5000: the snapshot of 5000 has no order
  const { simulation, events, variables } = await started('restart.xml', operator('restart'));
  await simulation.advance(60_000);
  const operation = events.find((e) => e.type === 'operator' && e.action === 'restart');
  assert.deepEqual([operation.at, operation.from], [5000, 5000]);
  assert.equal(simulation.idOf('order', 'shop'), undefined);
  assert.equal((await variables('payments')).charges, 1);
  assert.ok(!events.some((e) => e.type === 'finding'));
  simulation.close();
});

test('fuzz finds the charge a crash repeats, and the crash is the one choice that breaks it', async () => {
  const shop = await world('restart.xml');
  const calm = await runEpisode(shop, { journal: [], horizon: 120_000 });
  assert.equal(calm.finding, null, 'without a crash the card is charged once');
  assert.ok(calm.journal.length > 10 && calm.journal.every((entry) => entry.value === 'snapshot'));

  // the finding comes at the 4th seed (about 250 ms an episode): the budget leaves room for a busy machine; fuzz stops at it
  const result = await fuzz(shop, { budget: 8000, horizon: 120_000, keep: false });
  assert.deepEqual(result.findings.map((f) => f.finding.promise), ['charged-once']);
  const faults = result.findings[0].journal.filter((entry) => entry.value !== entry.options[0]?.value);
  assert.deepEqual(faults.map((entry) => [entry.question, entry.value]), [['operator shop', 'crash']]);
  const text = report(result);
  assert.match(text, /operator chose crash \(operator shop\)\n\s+\d+ ms {2}shop crashed and started again from its snapshot at 0 ms/);
  assert.match(text, /order took checkout: open -> charging[\s\S]*shop crashed[\s\S]*order took checkout: open -> charging/);
});

test('a deploy moves the running order to the next version, in its own host', async () => {
  const { simulation, events, variables } = await started('deploy.xml', null);
  await simulation.advance(600);
  assert.equal((await variables('order', 'verify')).version, 2);
  assert.deepEqual(simulation.actors.get(simulation.idOf('order', 'verify')).configuration, ['open']);
  const operation = events.find((e) => e.type === 'operator');
  assert.deepEqual([operation.action, operation.versions], ['deploy', ['shop']]);
  const answered = events.find((e) => e.type === 'step' && e.chart === 'deployer' && e.event?.name?.startsWith('operator.'));
  assert.deepEqual([answered.event.name, answered.cause], ['operator.done', operation.cause]);
  await simulation.advance(1000);
  assert.equal((await variables('payments')).charges, 1, 'the new version charges as the old one did');
  simulation.close();
});
