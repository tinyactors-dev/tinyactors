// Every lab scenario (lab/scenarios/*.xml), replayed to its end in Node
// through the lab's engine (lab/engine.mjs), the code the page runs in its
// Worker: each <expect> is an assertion, so a scenario in the lab is one these
// tests prove. Every command the test sends and every event the engine posts
// is checked against its contract (contracts/lab-page.xsd, with sxml), and
// each party's card must list every chart it runs.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
import {LabEngine,PROTOCOL} from './lab/engine.mjs';
import {compileContracts,checkMessage} from './verify/contract.mjs';
const tinyactors=await import(process.env.LAB_ENGINE==='wasm'?'@tinyactors/wasm':'@tinyactors/node');
const contracts=compileContracts(['contracts/lab-page.xsd']);
const check=message=>{assert.equal(message.type,PROTOCOL);checkMessage(contracts,message.type,message.event,message.data)};

const scenarioFiles=readdirSync('lab/scenarios').filter(n=>n.endsWith('.xml')).sort();
const sources=[
  ...readdirSync('charts').filter(n=>n.endsWith('.scxml')).map(n=>['charts/'+n,readFileSync('charts/'+n,'utf8')]),
  ...scenarioFiles.map(n=>['lab/scenarios/'+n,readFileSync('lab/scenarios/'+n,'utf8')]),
  ['protocol/policy.js',readFileSync('protocol/policy.js','utf8')],
];
let events=[];
const engine=new LabEngine({tinyactors,sources,datamodel:process.env.LAB_DATAMODEL||'native',post:message=>{check(message);events.push(message)}});
const command=(event,data={})=>{const message={type:PROTOCOL,event,data};check(message);return engine.command(message)};
const of=kind=>events.filter(e=>e.event===kind).map(e=>e.data);
await engine.ready();
assert.deepEqual(of('ready')[0].scenarios.map(s=>s.file),scenarioFiles);

// Commands outside their contract are refused by it.
for(const [event,data] of [['load',{}],['run',{pace:-1}],['press',{person:'alice'}],['open',{person:'alice',url:'javascript:alert(1)'}],['jump',{}]])
  assert.throws(()=>check({type:PROTOCOL,event,data}),undefined,event+' '+JSON.stringify(data));

let checked=0;const unlisted=[];
for(const file of scenarioFiles){
  events=[];
  await command('load',{scenario:file});
  const scenario=of('scenario')[0];
  assert.equal(scenario.file,file);
  // The cast and their relationships are known before anything runs.
  const cast=new Map(scenario.cast.map(m=>[m.id,m]));
  for(const link of scenario.links)assert.ok(cast.has(link.from)&&cast.has(link.to),file+': the link '+JSON.stringify(link)+' joins two parties of the cast');
  for(const member of scenario.cast){
    assert.ok(member.label&&member.about,file+': '+member.id+' has a label and a sentence about it');
    assert.doesNotMatch(member.host,/\.lab$/,file+': '+member.id+' has a self-explanatory host name');
    if(member.kind!=='person')assert.ok(scenario.links.some(l=>l.from===member.id||l.to===member.id),file+': '+member.id+' is related to the rest of the cast');
  }
  assert.equal(of('message').length,0,file+': setting up (registration) is not shown on the wire');
  for(const [index,step] of scenario.steps.entries()){
    await command('step');
    const told=of('narration').at(-1);
    assert.equal(told.step,index);
    assert.ok(told.ok,file+', step '+(index+1)+' ('+step.kind+'): '+told.problem);
  }
  const progress=of('progress').at(-1);
  assert.deepEqual([progress.next,progress.total,progress.running,progress.busy],[scenario.steps.length,scenario.steps.length,false,false]);
  const messages=of('message');
  for(const message of messages){
    const ends=[message.from,message.to].map(id=>cast.has(id)||cast.has(id.replace(/ \(tab \d+\)$/,'')));
    assert.ok(ends.every(Boolean),file+': every message on the wire is between parties of the cast: '+message.from+' → '+message.to);
  }
  // Each party's card names every chart it was seen running.
  const configurations=of('configuration');
  for(const member of scenario.cast.filter(m=>m.kind!=='person')){
    const seen=new Set(configurations.filter(c=>c.party===member.id).flatMap(c=>c.actors.map(a=>a.chart)));
    assert.ok(seen.size,file+': '+member.id+' reported its actors');
    const missing=[...seen].filter(chart=>!member.charts.includes(chart));
    if(missing.length)unlisted.push(file+': '+member.id+' runs '+missing.join(' ')+', which its card does not list (it lists '+member.charts.join(' ')+'; seen: '+[...seen].join(' ')+')');
    for(const configuration of configurations.filter(c=>c.party===member.id))for(const actor of configuration.actors)assert.ok(actor.states.length,file+': '+actor.chart+' reports its active states');
  }
  // People act only through their browsers: the links and buttons the page offers.
  const browsers=of('browser');
  for(const person of scenario.cast.filter(m=>m.kind==='person'))assert.ok(browsers.some(b=>b.person===person.id),file+': '+person.id+'\'s browser is shown');
  checked+=events.length;
  console.log(file+': '+scenario.steps.length+' steps, '+scenario.steps.filter(s=>s.kind==='expect').length+' expectations held, '+messages.length+' messages on the wire, '+configurations.length+' configurations, '+events.length+' events within their contracts');
}

assert.deepEqual(unlisted,[],'every chart a party runs is on its card');

// A person's own action: Alice opens a link of her browser, presses a button, opens a tab.
events=[];
await command('load',{scenario:'upstream-login.xml'});
const link=of('browser').find(b=>b.person==='alice').links.find(l=>/\/login$/.test(l.url));
await command('open',{person:'alice',url:link.url});
let alice=of('browser').filter(b=>b.person==='alice').at(-1);
assert.equal(new URL(alice.url).host,'accounts.google.example','Alice\'s link takes her to Google\'s sign-in page');
assert.ok(alice.buttons.includes('Alice'),alice.buttons.join());
await command('press',{person:'alice',button:'Alice'});
alice=of('browser').filter(b=>b.person==='alice').at(-1);
assert.ok(alice.buttons.includes('Allow'),'Google asks for consent: '+alice.buttons.join());
const google=of('configuration').filter(c=>c.party==='https://accounts.google.example').at(-1);
assert.ok(google.actors.some(a=>a.chart==='authorize'&&a.states.some(s=>/consent/i.test(s))),'Google\'s authorize actor waits for consent: '+JSON.stringify(google.actors));
await command('tab',{person:'alice'});
assert.ok(of('browser').some(b=>b.person==='alice (tab 2)'&&b.tab));
await command('press',{person:'alice',button:'No such button'});
assert.match(of('failure').at(-1).message,/no button/);
checked+=events.length;
console.log('lab engine: '+checked+' messages checked against contracts/lab-page.xsd');
await engine.world?.close();
