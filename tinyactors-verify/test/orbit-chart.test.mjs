import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { orbitChart } from '../ui/lib/orbit-chart.js';

test('checkout parallel regions retain their own transition keys and final states', async () => {
  const store = { chartSource: name => readFile(new URL('../ui/examples/checkout/app/' + name + '.scxml', import.meta.url), 'utf8') };
  const { roots, byID } = await orbitChart(store, { chart: 'checkout' });
  assert.deepEqual(roots.map(n => n.id), ['cart', 'fulfilling', 'shipped']);
  assert.deepEqual(roots[1].children.map(n => n.id), ['payment', 'parcel']);
  assert.equal(byID.get('payment'), roots[1].children[0]);
  assert.equal(byID.get('fulfilling').transitions[0].key, 'fulfilling/0');
  assert.deepEqual(byID.get('authorizing').entry, [{ key:'authorizing/entry/0', label:'Send charge to payments' }]);
  assert.deepEqual(byID.get('authorizing').transitions[0].actions, [{ key:'authorizing/0/0', label:'Set charge' }]);
  assert.deepEqual(byID.get('paid'), { id:'paid', children:[], transitions:[], entry:[], exit:[] });
});

test('multiple action blocks and prefixed elements use document order without exposing script or payload text', async () => {
  const source = `<s:scxml xmlns:s="http://www.w3.org/2005/07/scxml">
    <s:state id="order">
      <s:initial><s:transition target="ready"/></s:initial>
      <s:onentry><s:script>doNotRun()</s:script></s:onentry>
      <s:onentry><s:raise event="notify"/></s:onentry>
      <s:state id="ready"><s:transition event="pay"/></s:state>
      <s:transition cond="available &amp;&amp; valid"><s:send event="charge" delay="1s"><s:content>{"hidden":true}</s:content></s:send><s:log/></s:transition>
      <s:transition/>
      <s:onexit><s:cancel sendid="timeout"/></s:onexit>
    </s:state></s:scxml>`;
  const { roots: [order] } = await orbitChart({ chartSource: () => source }, { chart:'order' });
  assert.deepEqual(order.entry.map(a => a.key), ['order/entry/0','order/entry/1']);
  assert.deepEqual(order.exit, [{ key:'order/exit/0', label:'Cancel timeout' }]);
  assert.equal(order.transitions[0].guard, 'available && valid');
  assert.deepEqual(order.transitions[0].actions.map(a => a.key), ['order/0/0','order/0/1']);
  assert.deepEqual(order.transitions[1], { key:'order/1', event:'', guard:'', target:'', actions:[] });
  assert.doesNotMatch(JSON.stringify(order), /doNotRun|hidden/);
});

test('unavailable or malformed source leaves the chart empty', async () => {
  for (const chartSource of [() => { throw Error('missing'); }, () => '<scxml>', () => '<html/>']) {
    assert.deepEqual(await orbitChart({ chartSource }, { chart: 'order' }), { roots:[], byID:new Map() });
  }
});

test('Verify help points to existing states, transitions, guards and actions', async () => {
  for (const world of ['support','obsidian']) {
    const data = JSON.parse(await readFile(new URL('../worlds/'+world+'/presentation.json',import.meta.url),'utf8'));
    for (const [chart,help] of Object.entries(data.charts)) {
      const folder = chart === 'writer' ? '../worlds/obsidian/' :
        ['login','publication'].includes(chart) ? '../../tinyactors-support/obsidian/charts/' : '../../tinyactors-support/charts/';
      const {byID} = await orbitChart({chartSource: () => readFile(new URL(folder+chart+'.scxml',import.meta.url),'utf8')},{chart});
      const states = [...byID.values()];
      const transitions = states.flatMap(s => s.transitions);
      const actions = [...states.flatMap(s => [...s.entry,...s.exit]), ...transitions.flatMap(t => t.actions)];
      const valid = {states:[...byID.keys()], transitions:transitions.map(t => t.key),
        guards:transitions.filter(t => t.guard).map(t => t.key), actions:actions.map(a => a.key)};
      for (const [kind,items] of Object.entries(help)) {
        if (['controls','title','plural'].includes(kind)) continue;
        for (const key of Object.keys(items)) assert.ok(valid[kind].includes(key), [world,chart,kind,key].join(' '));
      }
    }
  }
});
