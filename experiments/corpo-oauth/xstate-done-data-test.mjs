import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {createActor} from 'xstate';
import {buildMachine,XStateHost} from './xstate-runtime.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';

const node=(tag,attrs={},children=[])=>({ns:'http://www.w3.org/2005/07/scxml',tag,attrs,children,text:''});
const done=expr=>node('donedata',{},[node('content',{expr})]);
const compound=node('scxml',{name:'immediate-completion',initial:'active'},[
 node('datamodel',{},[node('data',{id:'outcome',expr:'null'})]),
 node('state',{id:'active',initial:'ready'},[
  node('final',{id:'ready'},[done('({ok:true,value:42})')]),
  node('transition',{event:'done.state.active',target:'completed'},[node('assign',{location:'outcome',expr:'_event.data'})]),
 ]),
 node('final',{id:'completed'},[done('outcome')]),
]);
const topLevel=node('scxml',{name:'immediate-root-final',initial:'completed'},[node('final',{id:'completed'},[done('({ok:false,error:"invalid_client"})')])]);
for(const [model,expected] of [[compound,{ok:true,value:42}],[topLevel,{ok:false,error:'invalid_client'}]]){
 const actor=createActor(buildMachine(model,{}),{input:{params:{},session:1}});
 actor.start();
 assert.equal(actor.getSnapshot().status,'done');
 assert.equal(JSON.stringify(actor.getSnapshot().output),JSON.stringify(expected),'Immediate final donedata must reach the completed snapshot');
 actor.stop();
}
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const profile of ['oauth21','oidc-dynamic']){
 const adapters=new DeterministicAdapters(),host=new Host(adapters),driver=new Scenario(host,adapters);driver.cfg=config(undefined,undefined,profile);
 try{
  if(engine==='xstate'){
   const outputs=[];host.start('client-auth',{cfg:driver.cfg,req:{authMethod:'unsupported'}},{onDone:value=>outputs.push(value)});await host.idle();
   assert.equal(outputs.length,1);assert.equal(JSON.stringify(outputs[0]),JSON.stringify({ok:false,error:'invalid_client'}));
  }
  const {response}=await driver.start('token',{authMethod:'unsupported',authScheme:'Bearer',grant_type:'authorization_code'});
  assert.equal(response.status,401);assert.deepEqual(response.body,{error:'invalid_client'});assert.equal(response.headers['WWW-Authenticate'],'Bearer realm="corpo"');
  assert.equal(adapters.effects.some(effect=>effect.type==='urn:corpo:store'),false,'Unsupported methods must finish before client lookup');
  console.log(engine+'/'+profile+': synchronous invoked completion preserves donedata');
 }finally{await host.close();adapters.close()}
}
