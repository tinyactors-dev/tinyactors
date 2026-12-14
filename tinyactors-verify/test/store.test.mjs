import { test } from 'node:test';
import assert from 'node:assert/strict';
import { getEventListeners } from 'node:events';
import { participants, waterfall } from '../ui/lib/domain.js';

// Simulate exactly the delivery order the browser sees on one EventSource.
class Source {
  constructor(url) { this.url = url; }
  message(event) { this.onmessage({ data: JSON.stringify(event) }); }
  snapshot(world) { this.message({ type: 'snapshot', world }); }
}

async function connected(t, mode) {
  globalThis.location = { search: '?source=' + mode };
  globalThis.EventSource = Source;
  t.after(() => { delete globalThis.location; delete globalThis.EventSource; });
  const { Store } = await import('../ui/lib/store.js?test=' + mode);
  const store = new Store();
  const initial = { name: 'shop', mode, seed: 1, kept: [{ id: 'duplicate-charge' }] };
  const fetch = t.mock.method(globalThis, 'fetch', async () => Response.json(initial));
  await store.load();
  store.connect();
  assert.equal(store.source.url, (mode === 'simulation' ? '' : '/' + mode) + '/api/stream?snapshot=1');
  assert.equal(store.online, false);
  store.source.snapshot(initial);
  assert.equal(store.online, true);
  return { store, initial, fetch };
}

for (const mode of ['fuzz', 'live']) {
  test(mode + ' resynchronizes from the stream and never replays a stored simulation', async t => {
    const { store, initial, fetch } = await connected(t, mode);
    assert.deepEqual(store.kept, []);
    await assert.rejects(store.replayFinding('duplicate-charge'), /Simulation only/);
    store.source.message({ type: 'actor', id: 'old', group: 'shop' });
    store.source.message({ type: 'finding', promise: 'earlier' });
    store.source.onerror();
    assert.equal(store.online, false);
    store.source.snapshot({
      ...initial, seed: 2, findings: [{ promise: 'charged-once' }],
      applications: [{ name: 'shop' }],
      actors: [{ id: 'card', group: 'shop', chart: 'card' }],
      recentActors: [{ id: 'order', group: 'shop', chart: 'order', ended: 0 }],
      recent: [{ type: 'step', actor: 'order', id: 'first' }],
    });
    store.source.message({ type: 'step', actor: 'card', id: 'next', cause: 'first' });
    assert.equal(store.online, true);
    assert.deepEqual(store.presentation, {});
    assert.equal(store.seed, 2);
    assert.equal(store.actors.has('old'), false);
    assert.deepEqual(store.findings, [{ promise: 'charged-once' }]);
    assert.deepEqual(participants(store)[0][1].map(actor => actor.id), ['card']);
    assert.deepEqual(waterfall(store).map(row => row.to), ['order', 'card']);
    store.source.snapshot({...initial,presentation:{charts:{card:{title:'Payment'}}}});
    assert.equal(store.presentation.charts.card.title,'Payment');
    assert.equal(fetch.mock.callCount(), 1);
  });
}

test('a refused replay releases the listener, and a retry accepts the snapshot before the command response', async t => {
  const { store, initial } = await connected(t, 'simulation');
  const id = store.kept[0].id;
  store.run = async () => ({ ok: false, error: 'missing recording' });
  await assert.rejects(store.replayFinding(id), /missing recording/);
  assert.equal(getEventListeners(store, 'world').length, 0);
  store.run = async () => {
    store.source.snapshot({ ...initial, findings: [{ promise: 'charged-once' }] });
    return { ok: true };
  };
  await store.replayFinding(id);
  assert.equal(store.findings[0].promise, 'charged-once');
});
