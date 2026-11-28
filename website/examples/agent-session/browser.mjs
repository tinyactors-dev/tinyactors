import { compileCharts, Host, MemoryStore, SimulatedClock } from '@tinyactors/wasm';
import { SimulatedModel } from './simulated-model.mjs';

const clock = new SimulatedClock();
const llm = new SimulatedModel(clock);       // answers in 2 s of simulated time
const model = {
  receive(send) {                            // the chart's <send type="model">
    const { sender, sendid, data } = send;   // read now: the send is readable only in this call
    llm.complete(data.history).then(         // the session goes on while the model works
      (text) => sender.send('reply', { turn: data.turn, text }),
      () => host.fail(sender, sendid),       // the session gets error.communication
    );
  },
};
const store = new MemoryStore();             // or SQLiteStore(path), or your database
const chart = await fetch(new URL('session.scxml', import.meta.url)).then((response) => response.text());
const compiled = compileCharts([{ name: 'session.scxml', text: chart }]);
const host = new Host(compiled, {
  system: 'chat', clock, store, ioProcessors: { model },
  resident: 10,                              // at most 10 sessions in memory, the rest in the store
  log: (entry) => console.log(`${clock.now / 1000}s ${entry.text}`),
});
compiled.close();

const ada = host.spawn('session', { name: 'ada' });
const bob = host.spawn('session', { name: 'bob' });
for (let i = 0; i < 998; i++) host.spawn('session');
await host.idle();
const where = (actor) => (store.blobs.has(actor.id) ? 'in the store' : 'in memory');
console.log(`${store.blobs.size} of 1000 sessions in the store`);
console.log(`ada is ${where(ada)}`);

ada.send('message', { text: 'Find me a flight to Lisbon' }); // wakes ada from the store
await llm.wait(host, 10_000);
console.log(`ada is ${where(ada)}`);
llm.latency = 45_000; // the model is slow now
bob.send('message', { text: 'Summarize this 300-page contract' });
await llm.wait(host, 60_000);
host.close();
