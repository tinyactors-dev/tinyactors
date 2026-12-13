import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { controls, receipt } from '../ui/lib/driver-controls.js';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

const help = JSON.parse(readFileSync(new URL('../ui/help/obsidian.json',import.meta.url)));
const store = () => ({mode:'simulation',actors:new Map(),part:()=>({kind:'driver'}),choices:new Map(),clock:{running:false}});
test('shortcuts follow driver data and respect takeover and read-only sources', () => {
  const s = store();
  const a = {id:'1',chart:'writer',variables:{slugs:['coffee'],notes:{tea:'text'},running:{tea:'revision'}}};
  assert.deepEqual(controls(s,a,help).map(c=>c.label),['Write coffee']);
  const value = {action:'write',slug:'coffee',extra:'from chart'};
  s.choices.set('1',{id:'1',actor:'1',options:[{value}]});
  assert.deepEqual(controls(s,a,help)[0].command,{name:'choice.answer',args:{id:'1',value}});
  for (const mode of ['fuzz','live']) {
    s.mode = mode;
    assert.deepEqual(controls(s,a,help),[]);
  }
});

for (const refuse of [false,true]) test('phone writes locally then publishes with '+(refuse?'a refused draft':'a server receipt'),async t => {
  const world = await loadWorld(new URL('../worlds/obsidian/',import.meta.url).pathname);
  const sim = await Simulation.start(world,{seed:1});
  t.after(()=>sim.close());
  const s = store();
  s.observations = sim.observations;
  const actor = async () => {
    const writer = sim.host.actor('phone.writer');
    const a = {id:String(writer.id),chart:'writer',variables:(await writer.context()).variables};
    s.actors.set(a.id,a);
    return a;
  };
  const [write] = controls(s,await actor(),help);
  assert.equal(write.label,'Write orders');
  await sim.apply(write.command.name,write.command.args);
  const publish = controls(s,await actor(),help).find(c=>c.label==='Publish orders');
  assert.equal(receipt(s,write).message,'Saved on this device');
  assert.equal((await sim.host.actor('catalog').context()).variables.rows['news:orders'],undefined);
  if (refuse) await sim.apply('link.once',{link:'phone.http',event:'put.draft',outcome:'refuse'});
  publish.since = sim.observations.at(-1);
  await sim.apply(publish.command.name,publish.command.args);
  const {message,record} = receipt(s,publish);
  if (refuse) {
    assert.equal(record,undefined);
    assert.match(message,/Waiting for the server/);
  } else {
    assert.match(message,/Published/);
    assert.equal(record.data.markdown,(await actor()).variables.notes.orders);
    assert.equal(record.data.revision,(await sim.host.actor('site').context()).variables.live.orders.revision);
  }
  assert.equal(sim.clock.now,0);
});
