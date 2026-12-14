import { test } from 'node:test';
import assert from 'node:assert/strict';
import { cpSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { tmpdir } from 'node:os';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

async function example() {
  const dir = mkdtempSync(join(tmpdir(),'passive-'));
  cpSync(new URL('./worlds/shop/',import.meta.url),dir,{recursive:true});
  const file = join(dir,'restart.xml');
  writeFileSync(file,readFileSync(file,'utf8').replace('</world>',`
  <monitor name="audit" chart="world/audit.scxml">
    <subscribe from="shop" on="receive" events="checkout"/>
    <subscribe from="shop" on="send" events="charge" as="requested"/>
    <subscribe from="shop" on="enter" states="charging" as="charging.started"/>
    <subscribe from="order" on="exit" states="open" as="closed"/>
    <subscribe from="shop" on="lifecycle" events="spawned ended crash restart"/>
    <subscribe from="payments" on="send" events="charged" as="receipt"/>
    <subscribe from="payments" on="change" data="charges" as="counted"/>
  </monitor>
</world>`));
  writeFileSync(join(dir,'world/audit.scxml'),`<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
      name="audit" datamodel="ecmascript" initial="record">
    <datamodel><data id="seen" expr="0"/></datamodel>
    <state id="record">
      <transition event="counted">
        <send type="inspect" event="read"><param name="actor" expr="_event.data.actor"/></send>
        <send type="inspect" event="missing"><param name="actor" expr="'missing'"/></send>
      </transition>
      <transition event="read"><assign location="seen" expr="_event.data.variables.charges"/><script>_event.data.variables.charges = 100;</script></transition>
      <transition event="*"/>
    </state>
  </scxml>`);
  return loadWorld(file);
}

test('passive monitors see domain traffic, transitions, state and host lifecycle without changing the app', async t => {
  const s = await Simulation.start(await example(),{journal:['crash','restart'].map(value => ({question:'operator shop', value}))});
  t.after(() => s.close());
  await s.advance(10000);
  const events = s.history.filter(step => step.chart === 'audit' && step.event).map(step => step.event);
  const received = name => events.filter(e => e.name === name);
  for (const event of ['spawned','ended','checkout','charging.started','closed','crash','restart','requested','counted','receipt']) {
    assert.ok(received(event).length, event+' absent from '+events.map(e=>e.name).join(', '));
  }
  assert.equal(received('requested').length,1);
  assert.equal(received('requested')[0].data.amount,4200);
  assert.equal(received('receipt')[0].data.charge,'ch1');
  assert.equal(received('counted')[0].data.after,1);
  assert.equal(received('missing')[0].data.unavailable,true);
  assert.equal((await s.host.actor('audit').context()).variables.seen,1);
  assert.equal((await s.host.actor('payments').context()).variables.charges,1);
});

test('a lost reply still counts as a send and a scripted change is observed without an assign', async t => {
  const dir = mkdtempSync(join(tmpdir(),'scripted-'));
  cpSync(new URL('./worlds/shop/',import.meta.url),dir,{recursive:true});
  const file = join(dir,'lossy.xml');
  const payments = join(dir,'world/payments.scxml');
  writeFileSync(payments, readFileSync(payments,'utf8').replace('<assign location="charges" expr="charges + 1"/>','<script>charges++;</script>'));
  writeFileSync(file, readFileSync(file,'utf8').replace('</monitor>', '<subscribe from="payments" on="send" events="charged" as="receipt"/></monitor>'));
  const s = await Simulation.start(await loadWorld(file), {journal:[{question:'link shop>payments lossy',value:'lose'}]});
  t.after(() => s.close());
  await s.advance(1000);
  assert.ok(!s.history.some(step => step.chart === 'order' && step.event?.name === 'charged'));
  const events = s.history.filter(step => step.chart === 'charged-once').map(s=>s.event).filter(Boolean);
  assert.deepEqual(events.map(e=>e.name),['receipt','charged']);
  assert.equal(events[0].data.charge,'ch1');
  assert.equal(events[1].data.before,0);
  assert.equal(events[1].data.after,1);
  assert.ok(!('_targets' in events[1].data));
});
