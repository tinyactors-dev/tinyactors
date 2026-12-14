import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { tmpdir } from 'node:os';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

test('a chooser without options discovers public events in its active state and sends a valid example once', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'chooser-'));
  writeFileSync(join(dir,'world.xml'), `<world xmlns="https://tinyactors.dev/ns/verify" name="basket">
    <driver name="alice" chart="customer.scxml"/>
  </world>`);
  writeFileSync(join(dir,'customer.scxml'), `<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
      name="customer" datamodel="ecmascript" initial="shopping">
    <datamodel><data id="count" expr="0"/></datamodel>
    <state id="shopping">
      <transition event="item.add">
        <assign location="count" expr="count + _event.data.quantity"/>
      </transition>
      <transition event="tick" target="paying"/>
      <invoke type="verify:chooser" src="episode" id="cart"/>
    </state>
    <state id="paying"><transition event="checkout" target="shopping"/></state>
  </scxml>`);
  writeFileSync(join(dir,'actions.json'), JSON.stringify({events:{customer:{
    'item.add': {type:'object',properties:{quantity:{type:'integer',minimum:1}},required:['quantity'],examples:[{quantity:0},{quantity:4}]},
    tick:{'x-internal':true}
  }}}));
  const s = await Simulation.start(await loadWorld(dir));
  try {
    await s.advance(1000);
    const {made} = await s.choices();
    assert.equal(made.length,1);
    assert.deepEqual(made[0].options,[{value:{event:'item.add',data:{quantity:4}}}]);
    assert.equal((await s.host.actor('alice').context()).variables.count,4);
  } finally { s.close(); }
});
