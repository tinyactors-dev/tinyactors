import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash} from './testing/deterministic-adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';
import {sxmlPath} from './toolchain.mjs';

const source='scenarios/token-deadline.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const faults=[
 ['clock',(type,event)=>type==='urn:corpo:clock'&&event==='now'],
 ['client-store',(type,event,data)=>type==='urn:corpo:store'&&event==='get'&&data.namespace==='clients'],
 ['code-hash',(type,event)=>type==='urn:corpo:crypto'&&event==='hash'],
];
for(const profile of ['oauth21','oidc-dynamic'])for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const adapters=new DeterministicAdapters(),host=new Type(adapters),driver=new Scenario(host,adapters);driver.cfg=config(undefined,undefined,profile);
 let capture=null,match=null,holdReply=null;
 const perform=adapters.perform.bind(adapters);
 adapters.perform=async(type,event,data,session)=>{
  const reply=await perform(type,event,data,session);
  if(match&&!capture&&match(type,event,data)){capture={session,reply};if(holdReply){holdReply.arrived();await holdReply.promise;return reply;}return null;}
  return reply;
 };
 const responses=id=>adapters.responses.filter(r=>r.requestId===id);
 const request=client=>({requestId:driver.id(),client_id:client.client_id,grant_type:'authorization_code',code:'unknown-code',code_verifier:'a'.repeat(43),redirect_uri:client.redirect_uris[0]});
 const complete=async(actor,id,status=400)=>{
  assert.equal(responses(id).length,1);assert.equal(responses(id)[0].status,status);if(status===400)assert.equal(responses(id)[0].body.error,'invalid_grant');else assert.equal(typeof responses(id)[0].body.access_token,'string');
  const count=adapters.effects.length;await host.advance(11);assert.equal(responses(id).length,1);assert.equal(adapters.effects.length,count);
  await assert.rejects(()=>host.send(actor,'request.deadline',{}),'Completed token request must reject further messages');
 };
 try{
  const registered=(await driver.start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'})).response;assert.equal(registered.status,201);
  const client=registered.body;
  for(const [label,predicate] of faults){
   capture=null;match=predicate;
   const input=request(client),actor=await host.spawn('token',{cfg:driver.cfg,req:input});await host.idle();assert.ok(capture,'Missing injected '+label+' effect');
   assert.equal(responses(input.requestId).length,0);await host.advance(9);assert.equal(responses(input.requestId).length,0);
   await host.advance(1);const timedOut=responses(input.requestId);assert.equal(timedOut.length,1);assert.equal(timedOut[0].status,503);assert.deepEqual(timedOut[0].body,{error:driver.cfg.issuer+'/errors/temporarily-unavailable'});
   const effects=adapters.effects.length;
   await assert.rejects(()=>host.send(capture.session,capture.reply[0],capture.reply[1]),'Late '+label+' reply must target an ended actor');
   await assert.rejects(()=>host.send(actor,'request.deadline',{}),'Timed-out token request must be terminal');
   await host.advance(20);assert.equal(responses(input.requestId).length,1);assert.equal(adapters.effects.length,effects);
   results.push({scenario:'token-deadline-'+label,engine,profile});
   capture=null;match=predicate;
   const delayed=request(client),delayedActor=await host.spawn('token',{cfg:driver.cfg,req:delayed});await host.idle();assert.ok(capture);
   await host.advance(9);assert.equal(responses(delayed.requestId).length,0);
   const held=capture;match=null;await host.send(held.session,held.reply[0],held.reply[1]);await host.idle();await complete(delayedActor,delayed.requestId);
   // A separate case releases a genuine processor promise after timeout. The
   // host retains the original reply correlation; this is not a dropped reply.
   let arrived,release,visible,timer,pending,advanced;
   const received=new Promise(resolve=>{arrived=resolve}),delivery=new Promise(resolve=>{release=resolve}),observed=new Promise(resolve=>{visible=resolve});
   const late=request(client);capture=null;match=predicate;holdReply={arrived,promise:delivery};
   adapters.onResponse=response=>{if(response.requestId===late.requestId)visible(response)};
   const bounded=new Promise((_,reject)=>{timer=setTimeout(()=>reject(Error('Deferred '+label+' did not reach token deadline')),3000)});
   try{
    pending=(async()=>{await host.spawn('token',{cfg:driver.cfg,req:late});await host.idle()})();pending.catch(()=>{});
    await Promise.race([received,bounded]);advanced=host.advance(10);advanced.catch(()=>{});
    const timeout=await Promise.race([observed,bounded]);assert.equal(timeout.status,503);assert.equal(timeout.body.error,driver.cfg.issuer+'/errors/temporarily-unavailable');
    const count=adapters.effects.length;release();await Promise.all([pending,advanced]);
    assert.equal(responses(late.requestId).length,1);assert.equal(adapters.effects.length,count);
   }finally{clearTimeout(timer);release();await Promise.allSettled([pending,advanced].filter(Boolean));holdReply=null;adapters.onResponse=()=>{};}

  }
  capture=null;match=null;
  const normal=request(client);normal.code='deadline-success-code';
  await adapters.perform('urn:corpo:store','put',{namespace:'codes',key:hash(normal.code),value:{client_id:client.client_id,redirect_uri:normal.redirect_uri,resource:driver.cfg.resource,scope:'mcp:read',subject:'deadline-user',challenge:hash(normal.code_verifier),challenge_method:'S256',expires:adapters.now()+120,consumed:false,refresh:false}},'test-fixture');
  const actor=await host.spawn('token',{cfg:driver.cfg,req:normal});await host.idle();await complete(actor,normal.requestId,200);
  results.push({scenario:'token-deadline-normal',engine,profile});
  console.log(profile+'/'+engine+': token lost-reply deadlines, delayed completion and cancellation passed');
 }finally{await host.close();adapters.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/token-deadline.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
