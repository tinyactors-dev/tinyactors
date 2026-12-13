import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';
import { revision } from '../../tinyactors-support/lib/news/post.mjs';

const schema = JSON.parse(readFileSync(new URL('../src/schemas/writer.json', import.meta.url), 'utf8'));
const example = action => schema.oneOf.find(v => v.properties.action.const === action).examples[0];
const world = await loadWorld(new URL('../worlds/obsidian/', import.meta.url).pathname);
for (const driver of world.drivers) if (driver.chart === 'writer') driver.params = { ...driver.params, drives: false };

test('writer form examples publish the supplied content and revision on the simulated site', async () => {
  const s = await Simulation.start(world, { seed: 1, journal: [] });
  const send = data => s.apply('driver.send', { actor: s.idOf('phone.writer'), event: 'act', data });
  const vars = async name => (await s.host.actor(name).context()).variables;
  try {
    const note = example('write');
    await send(note);
    const markdown = (await vars('phone.vault')).notes[note.slug];
    assert.ok(markdown.includes(note.body));
    await send(example('publish'));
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
  const send = data => s.apply('driver.send', { actor: s.idOf('phone.writer'), event: 'act', data });
  const vars = async name => (await s.host.actor(name).context()).variables;
  try {
    const slug = 'delayed-orders', title = 'Orders with a "pending" payment';
    await send({ action: 'write', slug, title, body: 'Check the reference before charging again.' });
    await send({ action: 'attach', slug });
    await send({ action: 'publish', slug });
    await s.advance(120_000);
    const page = (await vars('site')).live[slug];
    assert.equal(page?.title, title);
    assert.ok(page.images[slug + '-chart.png']);
    assert.ok((await vars('catalog')).rows['news:' + slug].markdown.includes('Check the reference before charging again.'));
    await send({ action: 'write', slug: 'payments' });
    assert.equal((await vars('phone.vault')).notes.payments,
      '---\ntitle: How the payments actor waits\ndescription: "An actor of one chart per payments, what it waits for and what it does when the answer is late; edit 3 of the walkthrough."\n---\n\nEvery payments waits for an answer. This is edit 3.\n\n## What it waits for\n\nIt holds its state until the answer comes.\n');
    assert.deepEqual(s.found, []);
  } finally { s.close(); }
});
