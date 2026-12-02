import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { SimulatedClock } from '@tinyactors/wasm';
import { compile, createOutbox, recipient, simulate } from './outbox.mjs';

const compiled = compile(readFileSync(new URL('./outbox.scxml', import.meta.url), 'utf8'));

try {
  const world = await simulate(compiled);
  try {
    await world.send('Lunch tomorrow?', 'Want to meet at noon?');
    assert.equal((await world.snapshot()).state, 'holding');
    await world.advance(7_999);
    assert.deepEqual((await world.snapshot()).inbox, []);
    await world.undo();
    await world.advance(1);
    const undone = await world.snapshot();
    assert.equal(undone.state, 'draft');
    assert.deepEqual(undone.inbox, []);
    assert.deepEqual(undone.messages.map(message => message.event),
      ['mail.send', 'outbox.held', 'mail.undo', 'outbox.restored']);

    await world.send('Lunch tomorrow?', 'How about 12:30?');
    await world.advance(8_000);
    const delivered = await world.snapshot();
    assert.equal(delivered.state, 'sent');
    assert.deepEqual(delivered.inbox, [
      { to: recipient, subject: 'Lunch tomorrow?', body: 'How about 12:30?', time: 16_000 },
    ]);
    await world.undo();
    assert.deepEqual((await world.snapshot()).inbox, delivered.inbox);
  } finally {
    world.close();
  }

  const adapterHost = await simulate(compiled);
  try {
    await adapterHost.send('A note', 'Read this later.');
    assert.equal((await adapterHost.snapshot()).remaining, 8_000);
  } finally {
    adapterHost.close();
  }

  const failureClock = new SimulatedClock();
  const rejected = await createOutbox(compiled, {
    clock: failureClock,
    deliver() { throw new Error('Provider unavailable'); },
  });
  try {
    await rejected.send('A note', 'Try again.');
    failureClock.increment(8_000);
    assert.equal(await rejected.state(), 'draft');
  } finally {
    rejected.close();
  }
  console.log('Undo before the deadline restores the draft without delivering it.');
  console.log('At the deadline, the same statechart asks the mail handler to deliver the message.');
  console.log('A failed delivery returns to the draft.');
} finally {
  compiled.close();
}
