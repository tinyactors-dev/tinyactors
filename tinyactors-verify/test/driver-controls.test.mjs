import { action, eventName } from '../ui/lib/domain.js';
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { controls, receipt, taskFor } from '../ui/lib/driver-controls.js';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

const help = JSON.parse(readFileSync(new URL('../worlds/obsidian/presentation.json',import.meta.url)));
const store = () => ({mode:'simulation',actors:new Map(),part:()=>({kind:'driver'}),choices:new Map(),clock:{running:false}});
test('shortcuts follow driver data and respect takeover and read-only sources', () => {
  const s = store();
  const a = {id:'1',chart:'writer',variables:{slugs:['coffee'],notes:{tea:'text'},running:{tea:'revision'}}};
  assert.deepEqual(controls(s,a,help).map(c=>c.label),['Write coffee']);
  assert.deepEqual(controls(s,a,help)[0].command,{name:'driver.send',args:{actor:'1',event:'note.write',data:{slug:'coffee'}}});
  const value = {event:'note.write',data:{slug:'coffee',extra:'from chart'}};
  s.observations = [];
  assert.equal(taskFor(s,a,help,value).label,'Write coffee');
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

test('driver labels distinguish choices without disclosing note text', () => {
  const docs = {'note.write':{title:'Write a note'}, 'server.restart':{title:'Restart server'}};
  const data = {slug:'tea',body:'private'};
  const spec = help.charts.writer.controls;
  assert.equal(action({event:'note.write',data},docs,spec),'Write tea');
  assert.equal(eventName({name:'note.write',data},docs,spec),'Write tea');
  assert.equal(action('server.restart',docs),'Restart server');
  assert.equal(eventName({name:'published',data}),'published');
});

test('receipts correlate domain-specific records using the configured fields', () => {
  const rule = {receipt:{start:'checked',match:'batch',end:'finished',result:'passed',
    record:{kind:'manifest'},stages:[{kind:'manifest',where:{ready:true},label:'Ready'}]}};
  const s = store();
  s.observations = [
    {actor:'courier',key:'A',kind:'checked',data:{batch:0}},
    {actor:'hub',key:'A',kind:'manifest',data:{batch:0,ready:true}},
    {actor:'hub',key:'A',kind:'manifest',data:{batch:1,ready:true}},
    {actor:'courier',key:'A',kind:'finished',data:{batch:0,passed:false}},
  ];
  const result = receipt(s,{actor:'courier',key:'A',rule});
  assert.equal(result.record,s.observations[1]);
  assert.equal(result.message,'Ready · Result false');
});
