import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,NOW,hash} from './testing/deterministic-adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';
import {sxmlPath} from './toolchain.mjs';

const source='scenarios/request-lifecycle.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a);d.cfg=config(undefined,undefined,profile);const configuration=JSON.stringify(d.cfg);
 const perform=a.perform.bind(a);let predicate=null,captured=null;
 a.perform=async(type,event,data,session)=>{const reply=await perform(type,event,data,session);if(predicate&&!captured&&predicate(type,event,data)){captured={session,reply};return null;}return reply;};
 const responses=id=>a.responses.filter(r=>r.requestId===id);
 const registerRequest={redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'client_secret_basic'};
 try{
  const registration=await d.start('register',registerRequest),client=registration.response.body;
  assert.equal(registration.response.status,201);
  const auth={client_id:client.client_id,client_secret:client.client_secret,authMethod:'client_secret_basic'};
  const family='lifecycle-family-'+profile;
  const scope=profile==='oidc-dynamic'?'openid mcp:read':'mcp:read';
  await perform('urn:corpo:store','put',{namespace:'families',key:family,value:{client_id:client.client_id,subject:'lifecycle-subject',resource:d.cfg.resource,scope,created_at:NOW,expires:NOW+3600,revoked:false}},'lifecycle-fixture');
  const bearer=a.jwt('corpo',{iss:d.cfg.issuer,aud:d.cfg.resource,sub:'lifecycle-subject',client_id:client.client_id,jti:family,sid:family,scope,iat:NOW,exp:NOW+3600},'at+jwt');
  const authorizeRequest={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'mcp:read',prompt:'none',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',browserBinding:'lifecycle-browser',flow:'lifecycle-flow'};
  const cases=[
   ['register-clock','register',()=>({...registerRequest}),type=>type==='urn:corpo:clock'],
   ['register-random','register',()=>({...registerRequest}),(type,event)=>type==='urn:corpo:crypto'&&event==='random'],
   ['register-store','register',()=>({...registerRequest}),(type,event,data)=>type==='urn:corpo:store'&&event==='insert'&&data.namespace==='clients'],
   ['revoke-client','revoke',()=>({...auth,token:'unknown-lifecycle-token'}),(type,event,data)=>type==='urn:corpo:store'&&event==='get'&&data.namespace==='clients'],
   ['revoke-token','revoke',()=>({...auth,token:'unknown-lifecycle-token'}),(type,event,data)=>type==='urn:corpo:crypto'&&event==='hash'&&data.value==='unknown-lifecycle-token'],
   ['introspect-client','introspect',()=>({...auth,token:bearer}),(type,event,data)=>type==='urn:corpo:store'&&event==='get'&&data.namespace==='clients'],
   ['resource-signature','resource',()=>({bearer,rpcId:1,method:'ping'}),(type,event)=>type==='urn:corpo:crypto'&&event==='verify'],
   ['resource-family','resource',()=>({bearer,rpcId:1,method:'ping'}),(type,event,data)=>type==='urn:corpo:store'&&event==='get'&&data.namespace==='families'],
   ['authorize-session','authorize',()=>({...authorizeRequest}),(type,event,data)=>type==='urn:corpo:store'&&event==='get'&&data.namespace==='sessions'],
  ];
  if(profile==='oidc-dynamic')cases.push(['userinfo-signature','userinfo',()=>({bearer}),(type,event)=>type==='urn:corpo:crypto'&&event==='verify']);
  for(const [name,chart,request,match] of cases){
   const input={requestId:d.id(),...request()};captured=null;predicate=match;
   const actor=await h.spawn(chart,{cfg:d.cfg,req:input});await h.idle();assert.ok(captured,name+' must reach the selected I/O boundary');
   assert.equal(responses(input.requestId).length,0,name+' must wait for the missing reply');
   await h.advance(9);assert.equal(responses(input.requestId).length,0,name+' must not expire early');
   await h.advance(1);assert.equal(responses(input.requestId).length,1,name+' must have one deadline response');assert.equal(responses(input.requestId)[0].status,503,name);
   const count=a.effects.length;
   await assert.rejects(()=>h.send(captured.session,captured.reply[0],captured.reply[1]),name+' late reply must target an ended actor');
   await assert.rejects(()=>h.send(actor,'request.deadline',{}),name+' parent must be terminal');
   await h.advance(11);assert.equal(responses(input.requestId).length,1);assert.equal(a.effects.length,count,name+' must not resume after timeout');
   // A reply arriving before the limit completes the original request, with its
   // normal protocol outcome, and cancels the internal deadline.
   const delayed={requestId:d.id(),...request()};captured=null;predicate=match;
   const delayedActor=await h.spawn(chart,{cfg:d.cfg,req:delayed});await h.idle();assert.ok(captured,name+' delayed control');
   await h.advance(9);assert.equal(responses(delayed.requestId).length,0);
   const held=captured;predicate=null;await h.send(held.session,held.reply[0],held.reply[1]);await h.idle();
   assert.equal(responses(delayed.requestId).length,1,name+' delayed reply must complete');assert.notEqual(responses(delayed.requestId)[0].status,503,name+' delayed reply must retain normal outcome');
   if(name==='register-random')assert.equal(responses(delayed.requestId)[0].body.client_id_issued_at,a.now(),'Registration samples issuance time after delayed credential preparation');
   const completedCount=a.effects.length;await h.advance(11);assert.equal(responses(delayed.requestId).length,1);assert.equal(a.effects.length,completedCount,name+' completed request cancels deadline');
   await assert.rejects(()=>h.send(delayedActor,'request.deadline',{}));
   results.push({scenario:'request-lifecycle-'+name,engine,profile});
  }
  predicate=null;captured=null;
  // No clock dependency for decisions which do not use time.
  let clockCalls=0;
  a.perform=async(type,event,data,session)=>{if(type==='urn:corpo:clock'){clockCalls++;throw Error('Unexpected clock dependency');}return perform(type,event,data,session);};
  const invalid=(await d.start('register',{redirect_uris:[]})).response;assert.equal(invalid.status,400);
  const unauthenticated=(await d.start('resource',{rpcId:1,method:'ping'})).response;assert.equal(unauthenticated.status,401);
  const ordinary=(await d.start('authorize',{...authorizeRequest,flow:'no-clock-flow'})).response;assert.equal(ordinary.status,302);assert.equal(new URL(ordinary.headers.Location).searchParams.get('error'),'login_required');
  assert.equal(clockCalls,0);a.perform=perform;
  results.push({scenario:'request-lifecycle-no-unneeded-clock',engine,profile});
  // Browser transactions are bounded from entry while actual human interaction
  // is allowed to last longer than an ordinary request operation.
  const input={requestId:d.id(),...authorizeRequest,flow:'human-lifecycle-'+engine,prompt:'consent'};
  const actor=await h.spawn('authorize',{cfg:d.cfg,req:input});await h.idle();assert.equal(responses(input.requestId).length,1);assert.equal(responses(input.requestId)[0].status,302);
  const expired=a.expired.length;await h.advance(299);assert.equal(a.expired.length,expired);await h.advance(1);assert.equal(a.expired.length,expired+1);assert.equal(a.expired.at(-1).flow,input.flow);
  await assert.rejects(()=>h.send(actor,'google.callback',{requestId:d.id(),state:'late',browserBinding:input.browserBinding,code:'late'}));
  results.push({scenario:'request-lifecycle-browser-deadline',engine,profile});
  const maintenanceReplies=[];
  a.perform=async(type,event,data,session,operation)=>{
   const reply=await perform(type,event,data,session);
   if(type==='urn:corpo:crypto'&&event==='key-status')return new Promise(resolve=>maintenanceReplies.push({session,reply,signal:operation?.signal,resolve}));
   return reply;
  };
  await h.spawn('maintenance',{cfg:d.cfg});await h.idle();assert.equal(maintenanceReplies.length,1);assert.equal(maintenanceReplies[0].signal?.aborted,false);
  await h.advance(10);assert.equal(maintenanceReplies[0].signal.aborted,true,'Cycle timeout cancels the original external operation');
  await h.advance(60);assert.equal(maintenanceReplies.length,2);assert.notEqual(String(maintenanceReplies[0].session),String(maintenanceReplies[1].session),'A retry owns a new cycle actor');
  const beforeLate=a.effects.length;maintenanceReplies[0].resolve(maintenanceReplies[0].reply);await h.idle();assert.equal(a.effects.length,beforeLate,'Original late processor promise cannot advance the next cycle');
  await assert.rejects(()=>h.send(maintenanceReplies[0].session,maintenanceReplies[0].reply[0],maintenanceReplies[0].reply[1]),'Late direct reply targets an ended cycle actor');
  const maintenanceCount=a.effects.filter(effect=>effect.event==='key-maintain').length;maintenanceReplies[1].resolve(maintenanceReplies[1].reply);await h.idle();
  assert.equal(a.effects.filter(effect=>effect.event==='key-maintain').length,maintenanceCount+1,'Only the current cycle completes maintenance');
  results.push({scenario:'request-lifecycle-maintenance-cancellation',engine,profile});
  assert.equal(JSON.stringify(d.cfg),configuration,'Chart wall-clock samples must not mutate caller configuration');
  results.push({scenario:'request-lifecycle-config-immutable',engine,profile});
  console.log(engine+'/'+profile+': bounded requests, delayed/lost replies, cancelled children and browser lifetime checked');
 }finally{await h.close();a.close();}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during lifecycle verification');
writeFileSync('evidence/request-lifecycle.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
