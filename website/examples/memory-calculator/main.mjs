// The memory calculator in Node.js: what a thousand, a million and the most
// actors a host holds of the counter chart take in the core and on QuickJS,
// worked out from costs.json, and whether a million works out to what
// `mise run layout` wrote beside it. Run: node main.mjs
import { readFileSync } from 'node:fs';
import { core, quickjs, inUnits, exactly } from './costs.mjs';

const costs = JSON.parse(readFileSync(new URL('./costs.json', import.meta.url), 'utf8'));

for (const actors of [1000, 1_000_000, 8_388_606]) {
  const inCore = core(costs, actors).total;
  const started = quickjs(costs, actors).total;
  const handled = quickjs(costs, actors, { handled: true }).total;
  console.log(`${actors.toLocaleString('en')} actors`);
  console.log(`  in the core: ${exactly(inCore)} (${inUnits(inCore)})`);
  console.log(`  on QuickJS, started: ${exactly(started)} (${inUnits(started)})`);
  console.log(`  on QuickJS, after an event each: ${exactly(handled)} (${inUnits(handled)})`);
}

const { actors, ...want } = costs.check;
const got = { core: core(costs, actors).total, started: quickjs(costs, actors).total, handled: quickjs(costs, actors, { handled: true }).total };
const differ = Object.keys(want).filter((key) => want[key] !== got[key]);
console.log(differ.length === 0
  ? `${actors.toLocaleString('en')} actors work out to what mise run layout wrote`
  : `differs from mise run layout: ${differ.map((key) => `${key} ${got[key]}, not ${want[key]}`).join('; ')}`);
