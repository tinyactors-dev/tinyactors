// From the repository root, after building the native Node.js addon:
// node --expose-gc website/tools/measure-websocket-capacity.mjs 4000000
// Run each sample in a fresh process. This measures actors started in the
// online state of the preview chart, without sockets or other services.
import { readFileSync } from 'node:fs';
import { Host, SimulatedClock } from '../../tinyactors-napi/index.mjs';
import { compiled, machine, memory } from '../../tinyactors-napi/examples/memory/main.mjs';

const count = Number(process.argv[2] ?? 4_000_000);
if (!Number.isSafeInteger(count) || count < 1 || typeof global.gc !== 'function') {
  throw new Error('Provide a positive actor count and run Node.js with --expose-gc.');
}

const chart = readFileSync(new URL('../demos/homepage-motion/connection.scxml', import.meta.url), 'utf8');
const { image, name } = compiled(chart);
const makeHost = maxActors => new Host([image], {
  system: 'memory', datamodels: { node: {} }, clock: new SimulatedClock(),
  config: { system: { maxActors, tracing: true } },
});
const collect = () => { global.gc(); global.gc(); };
const keepAlive = setInterval(() => {}, 1000);

try {
  const warm = makeHost(64);
  try {
    warm.spawn(name);
    await warm.idle();
  } finally { warm.close(); }
  collect();
  const baseline = memory();
  const host = makeHost(count + 16);
  try {
    const batch = 10_000;
    for (let first = 0; first < count; first += batch) {
      for (let i = first; i < Math.min(count, first + batch); i++) host.spawn(name);
      await host.idle();
    }
    const { host: counters, pools } = await host.hostStats();
    const actors = pools.reduce((sum, pool) => sum + pool.actors.used, 0);
    if (actors !== count) throw new Error('Expected ' + count + ' actors, got ' + actors);
    collect();
    console.log(JSON.stringify({
      runtime: process.version, machine: machine(), actors,
      processBytes: memory() - baseline, coreRegionBytes: counters.regionBytes,
    }));
  } finally { host.close(); }
} finally { clearInterval(keepAlive); }
