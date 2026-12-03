import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { createLab } from './socket.mjs';

const source = readFileSync(new URL('../../demos/homepage-motion/connection.scxml', import.meta.url), 'utf8');
const lab = createLab(source);
try {
  assert.equal((await lab.read()).value, 'online');
  lab.drop();
  const waiting = await lab.read();
  assert.deepEqual(waiting.timers.map(timer => timer.due), [2000, 30000]);
  await lab.advance(waiting.timers[0]);
  assert.equal((await lab.read()).pending, 1);
  lab.reply(true);
  const reopened = await lab.read();
  assert.equal(reopened.value, 'online');
  assert.deepEqual(reopened.timers, []);
  console.log('Opening the socket cancels the 30-second timer.');
} finally {
  lab.close();
}

const retry = createLab(source);
try {
  retry.drop();
  await retry.advance((await retry.read()).timers[0]);
  await retry.read();
  retry.reply(false);
  const waiting = await retry.read();
  assert.deepEqual(waiting.timers.map(timer => timer.due), [4000, 30000]);
  await retry.advance(waiting.timers[0]);
  assert.equal((await retry.read()).pending, 2);
  console.log('A failed attempt schedules a retry at 4 seconds.');
  await retry.advance((await retry.read()).timers[0]);
  assert.equal((await retry.read()).value, 'offline');
  assert.equal((await retry.read()).pending, undefined);
  console.log('At 30 seconds the chart stops retrying.');
} finally {
  retry.close();
}
