// The episode and the boundary monitors: an accepted ask never answered,
// an answer the far end may not give, an error event reaching a chart.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { compileCharts } from '@tinyactors/node';
import { readFileSync } from 'node:fs';
import { CHARTS, startWorld } from './harness.mjs';

// A far end that counts `count` and answers it, and takes `swallow` without answering.
const counter = `<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="counter">
  <datamodel><data id="n" expr="0"/></datamodel>
  <state id="s">
    <transition event="count"><assign location="n" expr="n + 1"/>
      <send targetexpr="_event.origin" event="world.answer"><content expr="({ id: _event.sendid, event: 'counted', data: { n: n } })"/></send></transition>
    <transition event="swallow"><assign location="n" expr="n + 1"/></transition>
  </state></scxml>`;
const asker = `<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="asker">
  <state id="s">
    <transition event="go"><send type="count" eventexpr="_event.data.event"/></transition>
    <transition event="boom"><assign location="undeclared" expr="1"/></transition>
  </state></scxml>`;

const runtime = ['link', 'chooser', 'episode', 'unanswered', 'answers', 'errors'];
function charts() {
  return compileCharts([
    ...runtime.map((name) => ({ name: `${name}.scxml`, text: readFileSync(new URL(`${name}.scxml`, CHARTS), 'utf8') })),
    { name: 'counter.scxml', text: counter }, { name: 'asker.scxml', text: asker },
  ]);
}

async function world({ may = {} } = {}) {
  const routes = () => 'link';
  routes.types = ['count'];
  const w = startWorld({ charts: charts(), routes });
  const at = w.address;
  w.spawn('chooser', 'chooser', { seed: 1 });
  w.spawn('episode', 'episode', { chooser: at('chooser'), monitors: ['unanswered', 'answers', 'errors'].map(at), budget: '7200s', stopAtFirst: false,
                                  links: [{ name: 'asker>counter', address: at('link'), conditions: ['up'] }] });
  w.episode = 'episode';
  w.spawn('unanswered', 'unanswered', { episode: at('episode'), patience: '600s' });
  w.spawn('answers', 'answers', { episode: at('episode'), may });
  w.spawn('errors', 'errors', { episode: at('episode') });
  w.spawn('counter', 'counter');
  w.spawn('link', 'link', { name: 'asker>counter', far: at('counter'), chooser: at('chooser'), episode: at('episode') });
  w.spawn('asker', 'asker');
  await w.run(0);
  const send = async (event, data) => { w.host.send(at('asker'), event, data); await w.run(0); };
  const findings = async () => (await w.context('episode')).findings.map((f) => f.promise);
  return { w, send, findings };
}

test('an ask the far end took and never answered is a finding once its patience ran out', async () => {
  const { w, send, findings } = await world();
  await send('go', { event: 'count' });
  await send('go', { event: 'swallow' });
  await w.run(599_000);
  assert.deepEqual(await findings(), [], 'still within its patience');
  await w.run(2_000);
  assert.deepEqual(await findings(), ['answered'], 'the swallowed one, not the answered one');
});

test('an answer the far end may not give is a finding; one it may give is not', async () => {
  let { send, findings } = await world({ may: { count: { count: ['counted', 'refused'] } } });
  await send('go', { event: 'count' });
  assert.deepEqual(await findings(), []);
  ({ send, findings } = await world({ may: { count: { count: ['tallied'] } } }));
  await send('go', { event: 'count' });
  assert.deepEqual(await findings(), ['answers']);
});

test('an error event reaching a chart is a finding, once per error', async () => {
  const { send, findings } = await world();
  await send('go', { event: 'count' });
  assert.deepEqual(await findings(), []);
  await send('boom');
  await send('go', { event: 'count' });
  assert.deepEqual(await findings(), ['no-errors']);
});

test('the episode ends at its budget, or at its first finding, with its findings', async () => {
  const { w } = await world();
  w.host.send(w.address('episode'), 'finding', { promise: 'p', key: 'k', message: 'm' });
  await w.run(7200_000);
  assert.deepEqual(w.done.map((d) => d.data.findings.map((f) => f.promise)), [['p']], 'over at the budget, not before');
});
