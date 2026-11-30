import { test } from 'node:test';
import assert from 'node:assert/strict';
import { fakePage, fakeFiles, setup, audienceFile, fakeFetch, geminiReply } from './fakes.mjs';
import { createMemoryStore } from '../src/core/store.mjs';
import { AUDIENCE_NS, VOICE_NS } from '../src/core/site.mjs';

const home = 'https://www.tinyactors.dev';
const audience = `${home}/audiences/tech-lead.xml`;
const voice = `${home}/voices/tutorial.xml`;
const voiceIndex = `${home}/voices/index.xml`;
const audienceIndex = `${home}/audiences/index.xml`;
const index = (kind, ns, items) => `<${kind} xmlns="${ns}">${items.map(([id, href, name]) => `<item id="${id}" href="${href}">${name}</item>`).join('')}</${kind}>`;
const voiceFile = (name, line = 'Use examples.') => `<voice xmlns="${VOICE_NS}" id="tutorial" kinds="tutorial"><name>${name}</name><rule id="example">${line}</rule></voice>`;

test('refresh reads the two site indexes again, updates the page voice and preserves audience edits', async () => {
  const files = fakeFiles({
    [voice]: voiceFile('Original tutorial'),
    [voiceIndex]: index('voices', VOICE_NS, [['tutorial', 'tutorial.xml', 'Tutorial']]),
    [audienceIndex]: index('audiences', AUDIENCE_NS, [['lead', 'tech-lead.xml', 'Tech lead'], ['platform', 'agent-platform.xml', 'Agent platform']]),
  });
  const page = fakePage({ purpose: { kind: 'tutorial', voice, audiences: [audience] } });
  const fetch = fakeFetch(geminiReply('Checked it.'));
  const { reviewer, store } = await setup({ page, fetch, fetchFile: files });
  try {
    const edit = reviewer.getState().settings.audiences[0];
    await reviewer.dispatch({ type: 'settings.save', audience: { ...edit, description: 'My local description' } });
    files.files[audience] = audienceFile('tech-lead').replace(/<description>[^<]+/, '<description>Fresh server description');
    files.files[voice] = voiceFile('Updated tutorial', 'Use one running example.');
    files.files[voiceIndex] = index('voices', VOICE_NS, [['tutorial', 'tutorial.xml', 'Updated tutorial'], ['dario', 'dario.xml', 'Dario']]);
    await reviewer.dispatch({ type: 'catalog.refresh' });
    const s = reviewer.getState().settings;
    assert.deepEqual(s.voiceCatalog.map((entry) => entry.name), ['Updated tutorial', 'Dario']);
    assert.equal(s.voice.page.name, 'Updated tutorial');
    assert.equal(s.audiences.length, 2);
    assert.equal(s.audiences.find((a) => a.id === edit.id).description, 'My local description');
    assert.equal((await store.audiences()).find((a) => a.id === edit.id).site.description, 'Fresh server description');
    await reviewer.dispatch({ type: 'chat', text: 'Use the voice' });
    assert.match(JSON.stringify(fetch.requests.at(-1).body.systemInstruction), /Use one running example/);
    files.files[voiceIndex] = new Error('Unavailable');
    await assert.rejects(reviewer.dispatch({ type: 'catalog.refresh' }), /Voices: Unavailable/);
    assert.equal(reviewer.getState().settings.voiceCatalog.at(-1).name, 'Dario');
    assert.equal(files.asked.filter((url) => url === audienceIndex).length, 2);
    files.files[voiceIndex] = index('voices', VOICE_NS, [['tutorial', 'tutorial.xml', 'Tutorial again']]);
    await reviewer.dispatch({ type: 'catalog.refresh' });
    assert.deepEqual(reviewer.getState().settings.voiceCatalog.map((entry) => entry.name), ['Tutorial again']);
  } finally { reviewer.close(); }
});

test('clear rolls back kept text and removes review work across pages while retaining preferences', async () => {
  const store = createMemoryStore();
  const old = `${home}/old/`;
  await store.putSettings({ voice: 'A saved voice' });
  await store.putAnnotation({ page: old, id: 'old', state: 'draft' });
  await store.putConversation({ page: old, id: 'old', messages: [{ text: 'old' }] });
  await store.putReading({ page: old, audienceID: 'old', state: 'done' });
  await store.putPlan({ page: old, state: 'planned' });
  await store.putSite({ origin: home, state: 'done' });
  await store.putCheck({ page: old, results: [] });
  await store.putPage({ url: old, audienceIDs: null, suggestion: { state: 'ready', audienceIDs: ['old'] }, state: 'suggested' });
  await store.putPage({ url: `${home}/kept/`, audienceIDs: ['old'], from: 'user', state: 'set' });
  await store.putAudience({ id: 'old', name: 'Saved audience', source: 'user' });
  const page = fakePage({ text: 'Build better products.', purpose: { kind: 'tutorial', audiences: [audience] } });
  const { reviewer } = await setup({ store, page });
  try {
    page.select('Build better products.');
    const id = await reviewer.dispatch({ type: 'annotate', note: '' });
    await reviewer.dispatch({ type: 'edit', id, text: 'My replacement.' });
    await reviewer.dispatch({ type: 'keep', id });
    assert.equal(page.text, 'My replacement.');
    await reviewer.dispatch({ type: 'review.clear' });
    assert.equal(page.text, 'Build better products.');
    const after = JSON.parse(store.dump());
    for (const name of ['annotations', 'conversations', 'readings', 'plans', 'sites', 'checks']) assert.deepEqual(after[name], [], name);
    assert.equal(after.pages.find((r) => r.url === old).state, 'unset');
    assert.deepEqual(after.pages.find((r) => r.from === 'user').audienceIDs, ['old']);
    assert.equal(reviewer.getState().totals.pages, 0);
    assert.equal(reviewer.getState().settings.hasKey, true);
    assert.equal(reviewer.getState().settings.voice.instructions, 'A saved voice');
    assert.ok(after.audiences.some((a) => a.name === 'Saved audience'));
    page.select('Build better products.');
    await reviewer.dispatch({ type: 'annotate', note: '' });
    assert.equal(reviewer.getState().annotations.length, 1);
  } finally { reviewer.close(); }
});

test('refused storage leaves the preview and review intact and can be retried', async () => {
  const store = createMemoryStore();
  const clear = store.clearReview;
  store.clearReview = async () => { throw new Error('disk error'); };
  const { reviewer, page } = await setup({ store });
  try {
    page.select('Actors are cheap.');
    const id = await reviewer.dispatch({ type: 'annotate', note: '' });
    await reviewer.dispatch({ type: 'edit', id, text: 'Actor creation is cheap.' });
    await assert.rejects(reviewer.dispatch({ type: 'review.clear' }), /disk error/);
    assert.equal(reviewer.getState().annotations.length, 1);
    assert.match(page.text, /Actor creation is cheap/);
    store.clearReview = clear;
    await reviewer.dispatch({ type: 'review.clear' });
    assert.equal(reviewer.getState().annotations.length, 0);
    assert.match(page.text, /Actors are cheap/);
  } finally { reviewer.close(); }
});
