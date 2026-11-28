import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

const chart = await fetch(new URL('order.scxml', import.meta.url)).then((response) => response.text());
const compiled = compileCharts([{ name: 'order.scxml', text: chart }]);

// Every input goes through record(): the host's time, then the input.
const journal = [];
function apply(host, entry) {
  if (entry.spawn) host.spawn(entry.spawn, { name: entry.name });
  else host.send(entry.send);
}
function record(host, entry) {
  const line = JSON.stringify({ at: host.now(), ...entry });
  journal.push(line); // in production: append to a file or a table first
  apply(host, JSON.parse(line));
}

// A stand-in for the payment provider: it charges a card once per key.
const requests = [];
const cards = new Map();
const payments = {
  receive(send) {
    requests.push(send.data.key);
    if (!cards.has(send.data.key)) cards.set(send.data.key, send.data.amount);
  },
};
const nobody = { receive() {} }; // charges nobody

const order = { target: 'tinyactors://shop/@order-1' };
const clock = new SimulatedClock();
const live = new Host(compiled, { system: 'shop', clock, ioProcessors: { payments } });

record(live, { spawn: 'order', name: 'order-1' });
record(live, { send: { ...order, event: 'add', data: { sku: 'pen' } } });
record(live, { send: { ...order, event: 'add', data: { sku: 'notebook' } } });
record(live, { send: { ...order, event: 'checkout' } });
await live.idle();
clock.increment(30_000); // no answer: the chart charges again, with the same key
await live.idle();
clock.increment(5_000);
record(live, { send: { ...order, event: 'paid' } }); // the provider's webhook
await live.idle();

// Replay journal lines into a new host whose processor does nothing.
async function replay(lines) {
  const replayClock = new SimulatedClock();
  const host = new Host(compiled, { system: 'shop', clock: replayClock, ioProcessors: { payments: nobody } });
  for (const line of lines) {
    const entry = JSON.parse(line);
    replayClock.increment(entry.at - host.now());
    await host.idle();
    apply(host, entry);
    await host.idle();
  }
  return host;
}
const replayed = await replay(journal);

// Go on from the replay on the runtime's clock, with the real processor.
const restored = Host.restore(replayed.snapshot(), compiled, { system: 'shop', ioProcessors: { payments } });

for (const [name, host] of [['live', live], ['replay', replayed], ['restored', restored]]) {
  const actor = host.actor('order-1');
  const { value } = await actor.state();
  const { variables } = await actor.context();
  console.log(`${name}: ${JSON.stringify(value)} after ${variables.attempts} attempts, ${variables.items.join(', ')}`);
}
console.log(`${journal.length} inputs journaled; ${requests.length} charge requests, cards charged: ${[...cards.values()].join(', ')}`);

// A crash after the first charge, before its answer: the journal ends at the checkout.
const beforeAnswer = await replay(journal.slice(0, 4));
const crashClock = new SimulatedClock();
const recovered = Host.restore(beforeAnswer.snapshot(), compiled, { system: 'shop', clock: crashClock, ioProcessors: { payments } });
crashClock.increment(30_000); // the chart's timer charges again, with the same key
await recovered.idle();
const crashed = recovered.actor('order-1');
const { value } = await crashed.state();
const { variables } = await crashed.context();
console.log(`after a crash: ${JSON.stringify(value)} after ${variables.attempts} attempts; ${requests.length} charge requests, cards charged: ${[...cards.values()].join(', ')}`);

for (const host of [live, replayed, restored, beforeAnswer, recovered]) host.close();
compiled.close();
