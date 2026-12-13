// The link and the chooser: each outcome of each condition, against a far
// end with state (a counter that answers its new count), so a lost answer
// is told from a request that never arrived.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { compileCharts } from '@tinyactors/node';
import { readFileSync } from 'node:fs';
import { CHARTS, startWorld } from './harness.mjs';

const counter = `<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="counter">
  <datamodel><data id="n" expr="0"/></datamodel>
  <state id="s"><transition event="count">
    <assign location="n" expr="n + 1"/>
    <send targetexpr="_event.origin" event="world.answer"><content expr="({ id: _event.sendid, event: 'counted', data: { n: n } })"/></send>
  </transition></state></scxml>`;
// An application actor: each `go` is one request; it keeps what came back.
const asker = `<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="asker">
  <datamodel><data id="got" expr="[]"/><data id="sid"/></datamodel>
  <state id="s">
    <transition event="go"><send type="count" event="count" idlocation="sid"/></transition>
    <transition event="counted"><script>got.push(_event.data.n)</script></transition>
    <transition event="error.communication"><script>got.push('failed')</script></transition>
  </state></scxml>`;

function charts() {
  return compileCharts([
    { name: 'link.scxml', text: readFileSync(new URL('link.scxml', CHARTS), 'utf8') },
    { name: 'chooser.scxml', text: readFileSync(new URL('chooser.scxml', CHARTS), 'utf8') },
    { name: 'counter.scxml', text: counter },
    { name: 'asker.scxml', text: asker },
  ]);
}

// A world of one asker, its link and the counter; `chooser` its params
// (a seed, or a journal that forces each outcome).
async function world({ condition = 'up', chooser = { seed: 1 } } = {}) {
  const routes = () => 'link';
  routes.types = ['count'];
  const w = startWorld({ charts: charts(), routes });
  w.spawn('chooser', 'chooser', chooser);
  w.spawn('counter', 'counter');
  w.spawn('link', 'link', { name: 'asker>counter', far: w.address('counter'), chooser: w.address('chooser'), condition });
  w.spawn('asker', 'asker');
  await w.run(0);
  const go = async (times = 1) => { for (let i = 0; i < times; i++) w.host.send(w.address('asker'), 'go'); await w.run(0); };
  const seen = async () => ({ got: (await w.context('asker')).got, n: (await w.context('counter')).n });
  return { w, go, seen };
}
const forced = (condition, ...values) => ({ journal: values.map((value) => ({ question: `link asker>counter ${condition}`, value })) });

test('up: the far end acts and its answer comes back', async () => {
  const { go, seen } = await world();
  await go(2);
  assert.deepEqual(await seen(), { got: [1, 2], n: 2 });
});

test('down: refused before the far end acts', async () => {
  const { go, seen } = await world({ condition: 'down' });
  await go();
  assert.deepEqual(await seen(), { got: ['failed'], n: 0 });
});

test('lossy: a lost answer is lost after the far end acted; a dropped request never arrives', async () => {
  const { w, go, seen } = await world({ condition: 'lossy', chooser: forced('lossy', 'lose', 'drop', 'deliver') });
  await go(3);
  await w.run(3600_000);
  assert.deepEqual(await seen(), { got: [2], n: 2 }, 'the first counted and was not heard, the second never counted, the third was heard');
});

test('failing, duplicating, slow and reordering', async () => {
  let { go, seen } = await world({ condition: 'failing', chooser: forced('failing', 'refuse', 'deliver') });
  await go(2);
  assert.deepEqual(await seen(), { got: ['failed', 1], n: 1 });

  ({ go, seen } = await world({ condition: 'duplicating', chooser: forced('duplicating', 'duplicate') }));
  await go();
  assert.deepEqual(await seen(), { got: [1], n: 2 }, 'acted on twice, answered once');

  let w;
  ({ w, go, seen } = await world({ condition: 'slow', chooser: forced('slow', 'late') }));
  await go();
  assert.deepEqual((await seen()).got, [], 'not yet');
  await w.run(119_000);
  assert.deepEqual((await seen()).got, [], 'not before lateBy');
  await w.run(1_000);
  assert.deepEqual(await seen(), { got: [1], n: 1 });

  ({ w, go, seen } = await world({ condition: 'reordering', chooser: forced('reordering', 'hold', 'deliver') }));
  await go(2);
  assert.deepEqual(await seen(), { got: [2, 1], n: 2 }, 'the first answer after the second');
});

test('a condition set at run time applies to the next request', async () => {
  const { w, go, seen } = await world();
  await go();
  w.host.send(w.address('link'), 'link.condition', { condition: 'down' });
  await go();
  w.host.send(w.address('link'), 'link.condition', { condition: 'up' });
  await go();
  assert.deepEqual(await seen(), { got: [1, 'failed', 2], n: 2 });
});

test('the chooser: a seed reproduces a run, another seed makes another, a journal replays it', async () => {
  const run = async (chooser) => {
    const { w, go, seen } = await world({ condition: 'lossy', chooser });
    await go(40);
    await w.run(3600_000);
    return { seen: await seen(), made: (await w.context('chooser')).made, diverged: (await w.context('chooser')).diverged };
  };
  const a = await run({ seed: 7 });
  const b = await run({ seed: 7 });
  const c = await run({ seed: 8 });
  assert.deepEqual(b, a, 'the same seed, the same answers and the same run');
  assert.notDeepEqual(c.made, a.made, 'another seed answers otherwise');
  assert.ok(new Set(a.made.map((m) => m.value)).size === 3, 'every lossy outcome sampled in 40 requests');
  const replayed = await run({ journal: a.made });
  assert.deepEqual(replayed.seen, a.seen, 'the journal replays the run');
  assert.equal(replayed.diverged, 0);
});
