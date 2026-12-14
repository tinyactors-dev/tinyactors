// The simulation of the shop world: the relay answers only what the link
// decided, each step's cause is the step that sent what it took (through
// the relay too), and a run replays from its seed and journal.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

const SHOP = fileURLToPath(new URL('./worlds/shop/', import.meta.url));
const world = await loadWorld(SHOP);

// A simulation and every event it streams.
async function start(seed = 1) {
  const simulation = new Simulation(world, { seed });
  const events = [];
  simulation.on('event', (event) => events.push(event));
  await simulation.boot();
  const steps = () => events.filter((e) => e.type === 'step');
  const step = (id) => steps().find((s) => s.id === id);
  const actor = (name) => [...simulation.actors.values()].find((a) => a.name === name)?.id;
  return { simulation, events, steps, step, actor };
}

test('a send of a wrapped type goes to its link, and the answer comes back caused by the link\'s step', async () => {
  const { simulation, steps, step, actor } = await start();
  const order = actor('order');
  const link = simulation.describe().links[0].actor;
  const payments = actor('payments');
  await simulation.advance(1000); // the customer checks out
  const charged = steps().find((s) => s.actor === order && s.event?.name === 'charged');
  assert.ok(charged, 'the order was charged');
  assert.deepEqual(charged.entered, ['paid']);
  // its cause is the link's step that took the far end's answer, not the order's own send
  const answered = step(charged.cause);
  assert.equal(answered.actor, link);
  assert.equal(answered.event.name, 'world.answer');
  assert.equal(charged.message, answered.sends.find((s) => s.event === 'link.answer').id);
  // which the payments service's step caused, which the link's forwarding caused
  const charging = step(answered.cause);
  assert.deepEqual([charging.actor, charging.event.name], [payments, 'charge']);
  const forwarded = step(charging.cause);
  assert.deepEqual([forwarded.actor, forwarded.event.name], [link, 'link.request']);
  const checkout = step(forwarded.cause);
  assert.deepEqual([checkout.actor, checkout.event.name], [order, 'checkout']);
  // the order's send names its link actor as its target, through the relay
  assert.deepEqual(checkout.sends.find((s) => s.event === 'charge'), { id: forwarded.message, event: 'charge', sendid: 'send.1', type: 'payments', target: link });
  // causes come before their effects in the stream
  const order_ = steps().map((s) => s.id);
  for (const s of steps()) if (s.cause) assert.ok(order_.indexOf(s.cause) < order_.indexOf(s.id), `${s.id} after its cause`);
  simulation.close();
});

test('a lost answer: the far end acted, the sender heard nothing, and the loss is the link\'s step with its cause', async () => {
  // the chooser picks each outcome of a lossy link by weight; find a seed whose first request is lost
  for (let seed = 1; seed <= 60; seed++) {
    const { simulation, events, step, steps, actor } = await start(seed);
    await simulation.apply('link.condition', { link: 'shop>payments', condition: 'lossy' });
    await simulation.advance(1000);
    const lost = events.find((e) => e.type === 'observation' && e.kind === 'lost');
    if (!lost) { simulation.close(); continue; }
    const order = actor('order');
    const charges = events.filter((e) => e.type === 'observation' && e.kind === 'charged');
    assert.deepEqual(charges.map((c) => c.data.after), [1], 'the payments service charged once');
    assert.ok(!steps().some((s) => s.actor === order && s.event?.name === 'charged'), 'the relay did not answer the order');
    assert.deepEqual(simulation.actors.get(order).configuration, ['charging'], 'the order still waits');
    // the loss is the link's step taking the far end's answer, caused by the service's step
    const loss = step(lost.cause);
    assert.deepEqual([loss.chart, loss.event.name], ['link', 'world.answer']);
    assert.deepEqual([step(loss.cause).chart, step(loss.cause).event.name], ['payments', 'charge']);
    // and the chain goes back to the order's checkout
    let at = loss;
    const chain = [];
    while (at) { chain.unshift(`${at.chart} ${at.event?.name ?? '(start)'}`); at = at.cause && step(at.cause); }
    assert.deepEqual(chain.slice(0, 4), ['customer (start)', 'customer checkout.due', 'order checkout', 'link link.request']);
    // ten seconds later the order tries again
    await simulation.advance(10_000);
    assert.ok(steps().some((s) => s.actor === order && s.event?.name === 'charge.timeout'));
    simulation.close();
    return;
  }
  assert.fail('no seed of 60 lost the first answer');
});

test('a request the link refuses is the sender\'s error.communication, caused by the link\'s step', async () => {
  const { simulation, steps, step, actor } = await start();
  await simulation.apply('link.condition', { link: 'shop>payments', condition: 'down' });
  await simulation.advance(1000);
  const order = actor('order');
  const failed = steps().find((s) => s.actor === order && s.event?.name === 'error.communication');
  assert.deepEqual(failed.entered, ['retrying']);
  const refusing = step(failed.cause);
  assert.deepEqual([refusing.chart, refusing.event.name], ['link', 'link.request']);
  assert.equal(failed.message, refusing.sends.find((s) => s.event === 'link.fail').id);
  simulation.close();
});

test('a condition set by a person is the stream\'s link event, caused by the link\'s step', async () => {
  const { simulation, events, step } = await start();
  await simulation.apply('link.condition', { link: 'shop>payments', condition: 'slow' });
  const link = events.find((e) => e.type === 'link');
  assert.deepEqual([link.id, link.condition], ['shop>payments', 'slow']);
  assert.equal(step(link.cause).event.name, 'link.condition');
  assert.equal(simulation.describe().links[0].condition, 'slow');
  assert.ok(!simulation.commands().some((c) => c.name === 'link.condition' && c.args.condition === 'slow'));
  simulation.close();
});

test('a driver\'s buttons are the events its configuration accepts', async () => {
  const { simulation, actor } = await start();
  const customer = actor('customer');
  const buttons = () => simulation.commands().filter((c) => c.name === 'driver.send').map((c) => c.args.event).sort();
  assert.deepEqual(buttons(), ['checkout', 'checkout.due']);
  await simulation.apply('driver.send', { actor: customer, event: 'checkout' });
  assert.deepEqual(buttons(), [], 'waiting accepts nothing');
  assert.equal(simulation.clock.now, 0, 'a person acted before the customer\'s own timer');
  await assert.rejects(simulation.apply('driver.send', { actor: actor('order'), event: 'checkout' }), /no driver actor/);
  simulation.close();
});

test('a rewind replays the seed and the journal: the same steps, to the same time', async () => {
  const { simulation, steps } = await start(3);
  await simulation.advance(500);
  await simulation.apply('link.condition', { link: 'shop>payments', condition: 'lossy' });
  await simulation.advance(30_000);
  const original = steps().map((s) => [s.at, s.actor, s.event?.name, s.entered.join()]);
  const replayed = await simulation.replay({ at: 30_500 });
  const again = [];
  // the replay's own steps, gathered from its start
  const fresh = new Simulation(world, { seed: 3 });
  fresh.on('event', (e) => { if (e.type === 'step') again.push([e.at, e.actor, e.event?.name, e.entered.join()]); });
  await fresh.boot();
  fresh.journal = [];
  for (const entry of simulation.journal) { await fresh.advanceTo(entry.at); await fresh.apply(entry.name, entry.args); }
  await fresh.advanceTo(30_500);
  assert.deepEqual(again, original);
  assert.equal(replayed.clock.now, 30_500);
  assert.deepEqual(replayed.describe().actors, simulation.describe().actors);
  // before the condition changed: the link is up again
  const before = await simulation.replay({ at: 500, before: 0 });
  assert.equal(before.describe().links[0].condition, 'up');
  for (const s of [simulation, replayed, fresh, before]) s.close();
});

test('an application\'s charts that name their own system reach it in the same host', async () => {
  const systems = await loadWorld(fileURLToPath(new URL('./worlds/systems/', import.meta.url)));
  assert.deepEqual(systems.applications.map((a) => [a.name, a.system]), [['desk', 'verify'], ['support', 'support']]);
  const simulation = await Simulation.start(systems);
  const steps = [];
  simulation.on('event', (e) => { if (e.type === 'step') steps.push(e); });
  const desk = [...simulation.actors.values()].find((a) => a.name === 'desk').id;
  const pong = [...simulation.actors.values()].find((a) => a.name === 'pong').id;
  simulation.send(desk, 'go');
  await simulation.settle();
  const ping = steps.find((s) => s.event?.name === 'ping');
  const answered = steps.find((s) => s.event?.name === 'pong');
  assert.equal(ping.actor, pong);
  assert.deepEqual([answered.actor, answered.entered], [desk, ['done']]);
  // the send to support's address names the pong actor, and the trace crosses it
  assert.equal(steps.find((s) => s.id === ping.cause).actor, desk);
  assert.equal(steps.find((s) => s.id === ping.cause).sends[0].target, pong);
  assert.equal(answered.cause, ping.id);
  simulation.close();
});

test('a monitor receives a native event only from its subscribed source', async t => {
  const { simulation, steps, actor } = await start();
  t.after(() => simulation.close());
  const episode = simulation.host.actor('episode');
  episode.send('observation', { source: 'customer', kind: 'charged', key: 'charges', after: 2 });
  episode.send('observation', { source: 'payments', kind: 'audited', key: 'card' });
  await simulation.settle();
  const received = () => steps().filter(s => s.actor === actor('charged-once') && s.event).map(s => s.event.name);
  assert.deepEqual(received(), []);
  await simulation.advance(1000);
  assert.deepEqual(received(), ['charged']);
});
