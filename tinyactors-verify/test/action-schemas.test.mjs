import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import Ajv from 'ajv/dist/2020.js';
import formats from 'ajv-formats';
import { loadWorld } from '../src/world.mjs';
import { serve } from '../src/server.mjs';
import { actionSchemas } from '../src/action-schemas.mjs';
import { resolver } from '../ui/lib/schema-refs.js';

test('simulation exposes executable examples and rejects invalid payloads before writing a journal entry', async t => {
  const server = await serve(await loadWorld(new URL('../worlds/obsidian/',import.meta.url).pathname),{port:0,paused:true});
  t.after(()=>server.close());
  const read = async path => (await fetch(server.url+'/api/'+path)).json();
  const {events,documents} = await read('schemas');
  const commands = await read('commands');
  const ajv = new Ajv({strict:false});
  formats(ajv);
  for (const [key,doc] of Object.entries(documents)) ajv.addSchema(doc,'https://verify.invalid/'+key);
  for (const group of Object.values(events)) for (const doc of Object.values(group)) ajv.addSchema(doc);
  for (const command of commands) {
    assert.ok(command.schema.examples.length,command.title);
    const check = ajv.compile(command.schema);
    for (const args of command.schema.examples) assert.ok(check(args),command.title+' '+ajv.errorsText(check.errors));
  }
  const sim = server.simulation();
  const write = data => fetch(server.url+'/api/command',{method:'POST',body:JSON.stringify({
    name:'driver.send',args:{actor:sim.idOf('phone.writer'),event:'note.write',data},
  })});
  const before = sim.journal.length;
  const invalid = await write({slug:'INVALID'});
  assert.equal(invalid.status,400);
  assert.ok((await invalid.json()).issues.some(i => i.instancePath==='/slug'));
  assert.equal(sim.journal.length,before);
  const value = {slug:'my-note',title:'A new note',body:'First paragraph'};
  assert.equal((await write(value)).status,200);
  assert.deepEqual(sim.journal.at(-1).args.data,value);
  const bad = await fetch(server.url+'/api/command',{method:'POST',body:JSON.stringify({
    name:'driver.send',args:{actor:sim.idOf('ann'),event:'file.fix',data:{slug:'missing'}},
  })});
  assert.equal(bad.status,400);
});

test('world-local schema references resolve across documents, with escaped keys and lazy recursion', () => {
  const dir = mkdtempSync(join(tmpdir(),'verify-schema-'));
  const documents = {'parts.json':{$defs:{'line/item':{type:'object',properties:{cost:{$ref:'#/$defs/price'},child:{$ref:'#/$defs/line~1item'}},required:['cost']},price:{type:'integer',minimum:1}}}};
  const events = {buyer:{buy:{$ref:'parts.json#/$defs/line~1item',examples:[{cost:2}]}}};
  writeFileSync(join(dir,'actions.json'),JSON.stringify({events,documents}));
  const {catalog,validate} = actionSchemas({name:'demo',base:dir,drivers:[{chart:'buyer'}],processors:[],acceptance:{buyer:{transitions:[{events:['buy']}]}}});
  const doc = catalog.events.buyer.buy;
  const resolve = resolver(doc,catalog.documents);
  assert.equal(resolve(resolve(resolve(doc).properties.child).properties.cost).minimum,1);
  const sim = {actors:new Map([['1',{chart:'buyer'}]])};
  const input = data => validate(sim,'driver.send',{actor:'1',event:'buy',data});
  assert.equal(input({cost:1,child:{cost:0}})[0].instancePath,'/child/cost');
  assert.equal(input({cost:1,child:{cost:2}}),undefined);
  assert.throws(()=>resolver({})({$ref:'https://unknown.invalid/a'}),/Unknown schema/);
});

for (const path of ["worlds/obsidian", "worlds/attachments", "worlds/support-drive", "test/worlds/loop", "test/worlds/pricing", "test/worlds/shop", "ui/examples/checkout", "worlds/tickets"]) {
  test(path + ' event examples satisfy their own schemas', () => {
    const {events,documents} = JSON.parse(readFileSync(new URL('../'+path+'/actions.json',import.meta.url),'utf8'));
    const ajv = new Ajv({strict:false});
    formats(ajv);
    for (const [file,doc] of Object.entries(documents ?? {})) ajv.addSchema(doc,'https://verify.invalid/'+file);
    for (const [chart,group] of Object.entries(events)) {
      assert.ok(!group.act && !group.chosen,chart);
      for (const [name,schema] of Object.entries(group)) {
        const id = chart+':'+name;
        const check = ajv.compile({...schema,$id:'https://verify.invalid/'+id+'.schema.json'});
        assert.ok(schema.examples?.length,id);
        for (const example of schema.examples) assert.ok(check(example),id+' '+ajv.errorsText(check.errors));
      }
    }
  });
}
