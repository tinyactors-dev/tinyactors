// The home page's ten ants for a simulated minute, on the package the page
// runs: what the world told the page is counted and printed, so `mise run
// test` checks the colony (colony.mjs) against output.txt.
import { readFileSync } from 'node:fs';
import * as tinyactors from '@tinyactors/wasm';
import { createWorld } from '../../presence/world.mjs';
import { createColony } from './colony.mjs';

const chart = readFileSync(new URL('../../presence/visitor.scxml', import.meta.url), 'utf8');
const counts = {};
const colony = createColony(tinyactors, {
  createWorld, chart, random: mulberry32(11),
  emit(to, message) { counts[message.t] = (counts[message.t] ?? 0) + 1; },
});

await colony.run(1);
const all = await colony.world.host.actors();
const visitors = await colony.world.host.actors({ chart: 'visitor' });
console.log(`${all.length} actors on the host, ${visitors.length} of them running visitor.scxml`);
await colony.run(60);
const s = colony.world.stats();
console.log(`after a minute: ${s.ate} bites eaten, ${s.greetings} greetings, ${s.piles} piles of food on the field`);
console.log(`messages to the page: ${counts.trip} trips, ${counts.eat} bites, ${counts.greet} greetings`);
colony.close();

function mulberry32(seed) {
  return () => {
    seed = (seed + 0x6d2b79f5) | 0;
    let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
