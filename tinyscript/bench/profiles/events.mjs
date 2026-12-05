// The sessions profile's input (bench/profiles/README.md): 100 sessions, each the 100 events
// orders.js makes from the session's seed (1 to 100), all 10,000 shuffled into one random
// order with a seeded generator, so every engine is given the same events in the same order.
// Writes one event a line: the session's number, a tab, the event as JSON text.
//
//   node events.mjs > events.txt

import { events } from './orders.js';

const SESSIONS = 100;
let state = 20261205;
const next = (limit) => {
  state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
  return state % limit;
};

const all = [];
for (let session = 0; session < SESSIONS; session++) {
  for (const text of events(session + 1)) all.push(`${session}\t${text}`);
}
for (let i = all.length - 1; i > 0; i--) {
  const j = next(i + 1);
  [all[i], all[j]] = [all[j], all[i]];
}
process.stdout.write(`${all.join('\n')}\n`);
