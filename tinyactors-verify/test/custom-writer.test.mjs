import { test } from 'node:test';
import assert from 'node:assert/strict';
import { actionSchemas } from '../src/action-schemas.mjs';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';
import { revision } from '../../tinyactors-support/lib/news/post.mjs';

const world = await loadWorld(new URL('../worlds/obsidian/', import.meta.url).pathname);
for (const driver of world.drivers) if (driver.chart === 'writer') driver.params = { ...driver.params, drives: false };

test('writer form examples publish the supplied content and revision on the simulated site', async () => {
  const s = await Simulation.start(world, { seed: 1, journal: [] });
  const send = (event, data) => s.apply('driver.send', { actor: s.idOf('phone.writer'), event, data });
  const vars = async name => (await s.host.actor(name).context()).variables;
  try {
    const schema = actionSchemas(world).catalog.events.writer;
    const note = schema['note.write'].examples[0];
    await send('note.write', note);
    const markdown = (await vars('phone.vault')).notes[note.slug];
    assert.ok(markdown.includes(note.body));
    await send('note.publish', schema['note.publish'].examples[0]);
    await s.advance(120_000);
    const page = (await vars('site')).live[note.slug];
    assert.equal(page?.title, note.title);
    assert.equal(page.revision, revision(markdown, {}));
    assert.equal((await vars('catalog')).rows['news:' + note.slug].description, note.description);
    assert.deepEqual(s.found, []);
  } finally { s.close(); }
});

test('plain text, quoted titles and attachments survive publication alongside generated notes', async () => {
  const s = await Simulation.start(world, { seed: 1, journal: [] });
  const send = (event, data) => s.apply('driver.send', { actor: s.idOf('phone.writer'), event, data });
  const vars = async name => (await s.host.actor(name).context()).variables;
  try {
    const slug = 'delayed-orders', title = 'Orders with a "pending" payment';
    await send('note.write', { slug, title, body: 'Check the reference before charging again.' });
    await send('note.attach', { slug });
    await send('note.publish', { slug });
    await s.advance(120_000);
    const page = (await vars('site')).live[slug];
    assert.equal(page?.title, title);
    assert.ok(page.images[slug + '-chart.png']);
    assert.ok((await vars('catalog')).rows['news:' + slug].markdown.includes('Check the reference before charging again.'));
    await send('note.write', { slug: 'payments' });
    assert.equal((await vars('phone.vault')).notes.payments,
      '---\ntitle: How the payments actor waits\ndescription: "An actor of one chart per payments, what it waits for and what it does when the answer is late; edit 3 of the walkthrough."\n---\n\nEvery payments waits for an answer. This is edit 3.\n\n## What it waits for\n\nIt holds its state until the answer comes.\n');
    assert.deepEqual(s.found, []);
  } finally { s.close(); }
});

test('the chooser replays native writer events and offers publication only after a note exists', async () => {
  const automated = await loadWorld(new URL('../worlds/obsidian/', import.meta.url).pathname);
  const journal = ['note.write', 'note.publish'].map(event => ({
    question: 'phone writer', value: { event, data: { slug: 'orders' } },
  }));
  const desktop = { question: 'desktop writer', value: { event: 'rest', data: {} } };
  const s = await Simulation.start(automated, { seed: 1, journal: [journal[0], desktop, journal[1]] });
  try {
    await s.advance(170_000);
    const { made, diverged } = await s.choices();
    assert.equal(diverged, 0);
    const turns = made.filter(turn => turn.question === 'phone writer');
    assert.deepEqual(turns.map(turn => turn.value), journal.map(turn => turn.value));
    assert.equal(turns[0].options.some(option => option.value.event === 'note.publish'), false);
    const registry = actionSchemas(automated);
    for (const turn of turns) for (const { value } of turn.options) {
      assert.equal(registry.validate(s, 'driver.send', {actor: s.idOf('phone.writer'), ...value}), undefined);
    }
    const { live } = (await s.host.actor('site').context()).variables;
    assert.equal(live.orders.title, 'How the orders actor waits');
    assert.deepEqual(s.found, []);
  } finally { s.close(); }
});
