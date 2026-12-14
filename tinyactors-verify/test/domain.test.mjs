import { test } from 'node:test';
import assert from 'node:assert/strict';
import { monitors, participants, waterfall } from '../ui/lib/domain.js';

test('overview groups a device, folds the relay and counts a monitor by actor, even when its promise has another name', () => {
  const parts = new Map([
    ['phone.writer',{kind:'driver',meta:{}}],
    ['phone.plugin',{kind:'application',meta:{}}],
    ['link:api',{kind:'link',meta:{}}],
    ['site',{kind:'processor',meta:{'v:highlight':'live'}}],
    ['signed',{name:'signed',kind:'monitor',meta:{'html:title':'Sign-in requires tokens'}}],
  ]);
  const actors = new Map(['phone.writer','phone.plugin','link:api','site','signed'].map((name,id) => [id,{id,name,group:name}]));
  const stepList = [0,1,2,3,4].map(actor => ({id:actor+1,actor,cause:actor,event:{name:'publish'}}));
  const s = { part:k=>parts.get(k),parts,actors,stepList,steps:new Map(stepList.map(x=>[x.id,x])),
    observations:[],boundary:[],findings:[{actor:4,promise:'signed-in-holds-tokens'}] };
  assert.deepEqual(participants(s).map(([label,list])=>[label,list.length]),[['site',1],['phone',2]]);
  assert.equal(monitors(s)[0].findings.length,1);
  assert.equal(waterfall(s).at(-1).from,'phone.plugin');
  s.observations.push({cause:3,kind:'lost',data:{link:'api'}});
  assert.equal(waterfall(s)[2].label,'lost');
  assert.equal(waterfall(s,{all:true}).length,5);
});

test('live waterfall keeps unnamed sessions of one chart distinct through hidden relays', () => {
  const actors = new Map([
    ['support/1',{id:'support/1',name:'private-A',chart:'project',group:'support'}],
    ['relay',{id:'relay',name:'private-B',chart:'processor',group:'gateway'}],
    ['support/2',{id:'support/2',name:'private-C',chart:'project',group:'support'}],
  ]);
  const stepList = [...actors.keys()].map((actor,id) => ({ actor, id, cause: id - 1 }));
  const store = { actors, mode:'live', part:name => ({kind:name === 'support' ? 'application' : 'processor'}),
    observations:[], stepList, steps:new Map(stepList.map(s => [s.id, s])) };
  const rows = waterfall(store, { start:0, focus:'support/2', charts:{project:{title:'Repository'}} });
  assert.deepEqual(rows.map(({ fromID, toID }) => [fromID, toID]), [['support/1','support/2']]);
  assert.equal(rows[0].from, 'Repository 1');
  assert.equal(rows[0].to, 'Repository 2');
  assert.equal(waterfall(store, { focus:'support/1' }).length, 2);
  assert.equal(waterfall(store, { focus:'support/2', all:true })[0].fromID, 'relay');
});
