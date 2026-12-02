import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync,writeFileSync,existsSync} from 'node:fs';
import {Adapters,config,hash,random} from './adapters.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {Scenario} from './exercise.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {compatibilityProfiles} from './compatibility-config.mjs';
import {sxmlPath} from './toolchain.mjs';
import {compileContracts,validate,messageSchema,inputSchema} from './verify/contract.mjs';

// Observe the existing protocol scenarios at the public host/primitive boundary.
// Validation does not substitute a second implementation of protocol policy.
// The canonical contracts, compiled once (contracts/messages.xsd; docs/CONTRACTS.md).
const contracts=compileContracts(['contracts/messages.xsd']);
const sxml=sxmlPath();
execFileSync(sxml,['validate','--schema','schemas/features.xsd','scenarios/io-contract-compliance.xml']);
assert.equal(readFileSync('verify/contracts/json.xsd','utf8'),readFileSync('contracts/json.xsd','utf8'),"The verifier's copy of the contracts' JSON types must be the canonical file");
const initialFingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const records=[],restorers=[],faults=new WeakMap(),adapterEngines=new WeakMap(),tokenIssuers=new WeakMap();
function replace(object,key,replacement){const original=object[key];object[key]=replacement(original);restorers.push(()=>{object[key]=original})}
for(const AdapterType of [Adapters,DeterministicAdapters])replace(AdapterType.prototype,'perform',original=>async function(type,event,data,session,options){
 const engine=adapterEngines.get(this);
 if(type==='urn:corpo:http'&&event==='http.response'&&data.status===503&&tokenIssuers.get(this)?.has(data.requestId))assert.deepEqual(data.body,{error:tokenIssuers.get(this).get(data.requestId)+'/errors/temporarily-unavailable'},'Token availability uses its private issuer-scoped error identifier');
 records.push({kind:'message',engine,direction:'request',type,event,data:structuredClone(data)});
 const fault=faults.get(this);let reply;
 if(fault&&!fault.used&&fault.type===type&&fault.event===event){fault.used=true;reply=fault.dropReply?null:['error.communication',{reason:'processor_unavailable'}]}
 else reply=await original.call(this,type,event,data,session,options);
 if(reply)records.push({kind:'message',engine,direction:'reply',type,event:reply[0],data:structuredClone(reply[1])});
 return reply;
});
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 // Charts of another party, whose cfg is not the provider's configuration: the Self-Issued OP runs on
 // the End-User's device (OIDC Core 7) and is configured with that person's claims.
 const notProvider=new Set(['self-issued']);
 replace(Host.prototype,'spawn',original=>async function(chart,params){adapterEngines.set(this.adapters,engine);if(chart==='token'){if(!tokenIssuers.has(this.adapters))tokenIssuers.set(this.adapters,new Map());tokenIssuers.get(this.adapters).set(params.req?.requestId,params.cfg.issuer)}if(!notProvider.has(chart))records.push({kind:'configuration',engine,profile:params.cfg?.profile,data:structuredClone(params.cfg)});return original.call(this,chart,params)});
 replace(Host.prototype,'send',original=>async function(target,event,data){if(['google.callback','authentication.callback','consent.submit'].includes(event))records.push({kind:'browserInput',engine,expectedInvalid:event==='google.callback'&&data.code!==undefined&&data.error!==undefined,data:{event,data:structuredClone(data)}});return original.call(this,target,event,data)});
}
const faultChecks=[],auditChecks=[],timeoutChecks=[],lateAuditChecks=[];
const hostTypes=actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]);
async function unavailableProcessor(engine,Host,type,event){
 const adapters=new Adapters(),host=new Host(adapters),driver=new Scenario(host,adapters);const failure={type,event,used:false};
 try{
  if(type==='urn:corpo:authentication'){
   await driver.register();driver.cfg.authenticationProcessor='urn:corpo:authentication';driver.cfg.authenticationIssuer=driver.cfg.issuer;
   faults.set(adapters,failure);
   const response=(await driver.start('authorize',{client_id:driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'openid mcp:read',resource:driver.cfg.resource,code_challenge:hash(random()),code_challenge_method:'S256',state:random(),nonce:random(),browserBinding:random(),flow:random()})).response;
   if(response.status===302)assert.equal(new URL(response.headers.Location).searchParams.get('error'),'temporarily_unavailable');else{assert.equal(response.status,503);assert.equal(response.body.error,'temporarily_unavailable');}
   assert.equal(adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace IN ('codes','families','refresh')").get().n,0);
  }else if(type==='urn:corpo:http'||type==='urn:corpo:audit'){
   await driver.register();
   const request={client_id:driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'openid mcp:read',resource:driver.cfg.resource,code_challenge:hash(random()),code_challenge_method:'S256',state:random(),nonce:random(),browserBinding:random(),flow:random()};
   if(type==='urn:corpo:audit')driver.cfg.compatibilityProfiles=compatibilityProfiles().map(p=>({...p,enabled:p.id==='legacy-extra-scope',selector:p.id==='legacy-extra-scope'?driver.clientId:p.selector}));
   faults.set(adapters,failure);let response;
   if(type==='urn:corpo:http'){
    const started=await driver.start('authorize',request),google=new URL(started.response.headers.Location);assert.equal(google.origin,'https://accounts.google.com');
    const code=adapters.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'));
    response=await driver.input(started.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:request.browserBinding});
   }else response=(await driver.start('authorize',request)).response;
   if(isAuthorizationNavigation(response)){const target=authorizationURL(response);assert.equal(target.origin,'https://mcp-client.example');assert.equal(target.searchParams.get('error'),'temporarily_unavailable');assert.equal(target.searchParams.get('state'),request.state);assert.equal(target.searchParams.get('iss'),driver.cfg.issuer);assert.equal(target.searchParams.get('code'),null)}
   else{assert.equal(response.status,503);assert.equal(response.body.error,'temporarily_unavailable')}
   assert.equal(adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace IN ('codes','families','refresh')").get().n,0,'Unavailable processor must not create grants or tokens');
  }else{
   faults.set(adapters,failure);
   const response=(await driver.start('register',{redirect_uris:['https://mcp-client.example/callback']})).response;
   assert.equal(response.status,503);assert.equal(response.body.error,'temporarily_unavailable');
   assert.equal(adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace='clients'").get().n,0,'Unavailable primitive must not persist a client');
  }
  assert.ok(failure.used,'The real chart must invoke the unavailable processor');
  faultChecks.push({engine,profile:driver.cfg.profile,type,event,status:'passed'});
 }finally{await host.close();adapters.close()}
}
async function acknowledgedAudit(engine,Host,reject){
 let arrived,release,delivered=0;
 const received=new Promise(resolve=>{arrived=resolve}),delivery=new Promise(resolve=>{release=resolve});
 const failures=[],adapters=new Adapters({onAudit:async()=>{arrived();await delivery;if(reject)throw Error('audit sink unavailable');delivered++},onFailure:event=>failures.push(event)}),host=new Host(adapters),driver=new Scenario(host,adapters);
 try{
  await driver.register();
  driver.cfg.compatibilityProfiles=compatibilityProfiles().map(p=>({...p,enabled:p.id==='legacy-extra-scope',selector:p.id==='legacy-extra-scope'?driver.clientId:p.selector}));
  const before=adapters.responses.length;
  const request={client_id:driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'mcp:read profile',resource:driver.cfg.resource,code_challenge:hash(random()),code_challenge_method:'S256',state:random(),browserBinding:random(),flow:random()};
  const pending=driver.start('authorize',request);let settled=false;pending.then(()=>{settled=true},()=>{settled=true});
  await received;await new Promise(resolve=>setTimeout(resolve,25));
  assert.equal(settled,false,'Compatibility-dependent authorization must await audit acknowledgement');
  assert.equal(adapters.responses.length,before,'No redirect may precede acknowledgement');
  release();const {response}=await pending;
  if(reject){
   assert.equal(delivered,0);assert.equal(response.status,503);assert.equal(response.body.error,'temporarily_unavailable');assert.ok(failures.some(e=>e.type==='urn:corpo:audit'),'Rejected asynchronous sink must propagate through host error handling');
   assert.equal(adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace IN ('codes','families','refresh')").get().n,0);
   assert.ok(!adapters.responses.slice(before).some(r=>r.headers?.Location),'Failed audit must not expose a compatibility-adjusted redirect');
  }else{assert.equal(delivered,1);assert.equal(response.status,302);assert.equal(new URL(response.headers.Location).origin,'https://accounts.google.com');const responses=adapters.responses.length;await host.advance(6);assert.equal(adapters.responses.length,responses,'Acknowledgement must cancel its timeout')}
  auditChecks.push({engine,reject,status:'passed'});
 }finally{release();await host.close();adapters.close()}
}
async function auditDeadline(engine,Host){
 const adapters=new Adapters(),host=new Host(adapters),driver=new Scenario(host,adapters),requestId='audit-deadline-'+engine;
 try{
  await driver.register();driver.cfg.compatibilityProfiles=compatibilityProfiles().map(p=>({...p,enabled:p.id==='legacy-extra-scope',selector:p.id==='legacy-extra-scope'?driver.clientId:p.selector}));
  const fault={type:'urn:corpo:audit',event:'compatibility.applied',dropReply:true,used:false};faults.set(adapters,fault);
  await host.spawn('authorize',{cfg:driver.cfg,req:{requestId,client_id:driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'mcp:read profile',resource:driver.cfg.resource,code_challenge:hash(random()),code_challenge_method:'S256',state:random(),browserBinding:random(),flow:random()}});await host.idle();
  assert.ok(fault.used,'The independent audit processor must receive the request');
  assert.equal(adapters.responses.filter(r=>r.requestId===requestId).length,0);
  await host.advance(4);assert.equal(adapters.responses.filter(r=>r.requestId===requestId).length,0,'Audit deadline must not expire early');
  await host.advance(1);const responses=adapters.responses.filter(r=>r.requestId===requestId);assert.equal(responses.length,1);assert.equal(responses[0].status,503);assert.equal(responses[0].body.error,'temporarily_unavailable');assert.equal(responses[0].headers.Location,undefined);
  assert.equal(adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace IN ('codes','families','refresh')").get().n,0);
  timeoutChecks.push({engine,status:'passed'});
 }finally{await host.close();adapters.close()}
}
async function lateAuditCompletion(engine,Host,reject){
 let arrived,release,visible,actor,pending,advanced;
 const received=new Promise(resolve=>{arrived=resolve}),delivery=new Promise(resolve=>{release=resolve}),timeoutResponse=new Promise(resolve=>{visible=resolve});
 const requestId='late-audit-'+engine+'-'+reject,unhandled=[],onUnhandled=error=>unhandled.push(error);
 const adapters=new Adapters({onAudit:async()=>{arrived();await delivery;if(reject)throw Error('late audit sink failure')},onResponse:response=>{if(response.requestId===requestId)visible(response)}}),host=new Host(adapters),driver=new Scenario(host,adapters);
 driver.cfg=config(undefined,undefined,'oauth21');
 process.on('unhandledRejection',onUnhandled);let deadline;
 try{
  await driver.register();driver.cfg.compatibilityProfiles=compatibilityProfiles().map(p=>({...p,enabled:p.id==='legacy-extra-scope',selector:p.id==='legacy-extra-scope'?driver.clientId:p.selector}));
  const request={requestId,client_id:driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'mcp:read profile',resource:driver.cfg.resource,code_challenge:hash(random()),code_challenge_method:'S256',state:random(),browserBinding:random(),flow:random()};
  pending=(async()=>{actor=await host.spawn('authorize',{cfg:driver.cfg,req:request});await host.idle()})();pending.catch(()=>{});
  const bounded=new Promise((_,reject)=>{deadline=setTimeout(()=>reject(Error('Pending audit did not reach its timeout response')),3000)});
  await Promise.race([received,bounded]);advanced=host.advance(5);advanced.catch(()=>{});
  const response=await Promise.race([timeoutResponse,bounded]);assert.equal(response.status,503);assert.equal(response.body.error,'temporarily_unavailable');assert.equal(response.headers.Location,undefined);
  release();const settlements=await Promise.allSettled([pending,advanced]);
  for(const settlement of settlements)assert.equal(settlement.status,'fulfilled',settlement.reason?.message);
  assert.equal(adapters.responses.filter(r=>r.requestId===requestId).length,1,'Late completion must not emit a second response or redirect');
  assert.equal(adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace IN ('codes','families','refresh')").get().n,0);
  await assert.rejects(()=>host.send(actor,'late-application-send',{}),'Application sends to ended actors must still fail');
  assert.equal((await driver.start('register',{redirect_uris:['https://mcp-client.example/next']})).response.status,201,'The host remains usable after discarded late I/O');
  await new Promise(resolve=>setImmediate(resolve));assert.equal(unhandled.length,0,'Late I/O must not produce an unhandled rejection');
  lateAuditChecks.push({engine,reject,status:'passed'});
 }finally{clearTimeout(deadline);release();await Promise.allSettled([pending,advanced].filter(Boolean));process.removeListener('unhandledRejection',onUnhandled);await host.close();adapters.close()}
}
try{
 for(const runner of ['request-object-compliance-test.mjs','oidc-features-test.mjs','oidc-interactions-test.mjs','token-compliance-test.mjs','registration-compliance-test.mjs','metadata-compliance-test.mjs','compatibility-test.mjs','profile-test.mjs','maintenance-test.mjs','lifecycle-fault-test.mjs'])await import('./'+runner);
 for(const runner of ['authentication-test.mjs','grant-management-test.mjs','runtime-quiescence-test.mjs','request-lifecycle-test.mjs','oidc-claims-test.mjs','oidc-hybrid-test.mjs','oidc-jose-test.mjs','oidc-client-auth-test.mjs'])if(existsSync(runner))await import('./'+runner);
 for(const [engine,Host]of hostTypes){
  console.log('I/O expiry fixture: '+engine);
  const adapters=new Adapters(),host=new Host(adapters);
  try{await new Scenario(host,adapters).run()}finally{await host.close();adapters.close()}
  for(const [type,event]of [['urn:corpo:authentication','authentication.start'],['urn:corpo:clock','now'],['urn:corpo:crypto','random'],['urn:corpo:store','insert'],['urn:corpo:http','http.fetch'],['urn:corpo:audit','compatibility.applied']]){console.log('I/O unavailable processor fixture: '+engine+' / '+type);await unavailableProcessor(engine,Host,type,event)}
  await acknowledgedAudit(engine,Host,false);await acknowledgedAudit(engine,Host,true);
  {// A client ID metadata document the client-metadata chart refuses is forgotten by the HTTP processor.
   const adapters=new Adapters(),host=new Host(adapters),driver=new Scenario(host,adapters),url='https://refused-client.example/client.json';
   adapters.documents.set(url,{status:200,body:{client_id:url,client_name:'Refused document client',redirect_uris:[]}});
   try{const refused=(await driver.start('authorize',{client_id:url,redirect_uri:'https://refused-client.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash(random()),code_challenge_method:'S256',state:random(),browserBinding:random(),flow:random()})).response;
    assert.equal(refused.status,400);assert.ok(adapters.effects.some(e=>e.event==='http.document.forget'&&e.data.url===url),'A refused document is forgotten');}
   finally{await host.close();adapters.close()}}
  await auditDeadline(engine,Host);
  await lateAuditCompletion(engine,Host,false);await lateAuditCompletion(engine,Host,true);
 }
}finally{for(const restore of restorers.reverse())restore()}

// Every recorded record against the canonical contracts (contracts/messages.xsd: XSD 1.1, with sxml
// in process through verify/contract.mjs). Each distinct record is validated once: records that are
// the same JSON validate alike.
function validateRecords(){
 // Each profile's scopes, in order, from the profiles document every configuration is compiled from.
 const profileScopes=JSON.parse(execFileSync(sxml,['xquery','--context-item=authorization-profiles.xml','--method=json','--expression',"declare namespace p='urn:corpo:profiles'; map:merge(/*/p:profile ! map:entry(string(@xml:id), array{p:scope ! string()}))"],{encoding:'utf8'}));
 assert.deepEqual(profileScopes.oauth21,['mcp:read']);assert.deepEqual(profileScopes['oidc-dynamic'],['openid','mcp:read','offline_access']);
 const configs=contracts.definitions.configuration,token=contracts.definitions.tokenRequest;
 const browser=value=>{const input=inputSchema(contracts,value?.event);return input?validate(input,value):['undeclared browser input '+value?.event]};
 const verdicts=new Map(),once=(key,check)=>{if(!verdicts.has(key))verdicts.set(key,check());return verdicts.get(key)};
 const failures=new Map(),counts={},events=new Map(),engines=new Set(),profiles=new Set(),budget=new Set(),errorEngines=new Map();let hintVerify=false,configuredCompat=false,browserError=false;
 records.forEach((record,n)=>{
  const kind=record.kind;counts[kind]=(counts[kind]||0)+1;
  try{
   if(kind==='message'){
    const key=record.type+' / '+record.event,message=messageSchema(contracts,record.type,record.event);
    if(!message)throw Error('undeclared effect: '+key);
    const value={type:record.type,event:record.event,data:record.data},errors=once('message'+JSON.stringify(value),()=>validate(message.schema,value));
    if(errors.length)throw Error(key+': '+errors[0]);
    events.set(key,(events.get(key)||0)+1);
    if(record.event==='error.communication'){if(!errorEngines.has(record.type))errorEngines.set(record.type,new Set());errorEngines.get(record.type).add(record.engine)}
    if(record.type==='urn:corpo:store'&&record.data.namespace==='auth-budget')budget.add(record.event);
    if(key==='urn:corpo:crypto / verify'&&record.data.keyRef==='corpo')hintVerify=true;
   }else if(kind==='configuration'){
    const errors=once('configuration'+JSON.stringify(record.data),()=>validate(configs,record.data));
    if(errors.length)throw Error(errors[0]);
    engines.add(record.engine);profiles.add(record.profile);
    const features=record.data.features;assert.equal(record.data.scopes,features.scopes.join(' '));
    const expected=profileScopes[record.profile];assert.equal(features.oidc,expected.includes('openid'));assert.deepEqual(features.scopes,expected);
    if(record.data.compatibilityProfiles?.length)configuredCompat=true;
   }else if(kind==='browserInput'){
    const errors=once('browser'+JSON.stringify(record.data),()=>browser(record.data));
    if(record.expectedInvalid){if(!errors.length)throw Error('Ambiguous callback fixture passed its valid-input schema');counts.rejectedBrowserInput=(counts.rejectedBrowserInput||0)+1}
    else if(errors.length)throw Error(errors[0]);
    if(!record.expectedInvalid&&record.data.data.error)browserError=true;
   }
  }catch(error){
   // Every invalid record is reported, once per distinct error, before the stage fails.
   const key=kind+': '+String(error.message).split('\n')[0];if(!failures.has(key))failures.set(key,n);
  }
 });
 if(failures.size)throw new assert.AssertionError({message:failures.size+' distinct invalid I/O boundary records:\n'+[...failures].slice(0,60).map(([error,n])=>'record '+n+' / '+error).join('\n')});
 const runtimeNames={embedded:'tinyactors-embedded',cli:'tinyactors-cli',xstate:'xstate'};
 assert.deepEqual(engines,new Set((process.env.CORPO_RUNTIMES||'embedded').split(',').map(name=>runtimeNames[name.trim()])),[...engines].join());
 assert.deepEqual(profiles,new Set(['oauth21','oidc-dynamic','complete']),[...profiles].join());
 for(const event of ['get','insert','cas'])assert.ok(budget.has(event),[...budget].join());
 assert.ok(hintVerify&&configuredCompat&&browserError);
 for(const key of ['urn:corpo:crypto / request-signature','urn:corpo:crypto / request-signature.ok','urn:corpo:crypto / jwt-decode','urn:corpo:crypto / verify.ok','urn:corpo:crypto / key-maintain','urn:corpo:store / collect-budget','urn:corpo:audit / compatibility.applied'])assert.ok(events.get(key)>0,key);
 for(const processor of ['urn:corpo:authentication','urn:corpo:clock','urn:corpo:crypto','urn:corpo:store','urn:corpo:http','urn:corpo:audit'])assert.deepEqual(errorEngines.get(processor),engines,processor);
 // Client charts' and their device platform's messages are the lab's (lab-client-test.mjs, lab-mcp-client-test.mjs, lab-final-flows-test.mjs).
 const providerMessages=new Set(contracts.messages.filter(m=>!['urn:corpo:client','urn:corpo:platform'].includes(m.processor)).map(m=>m.processor+' / '+m.event));
 assert.deepEqual(new Set(events.keys()),providerMessages,'Declared message types not exercised: '+[...providerMessages].filter(key=>!events.has(key)).join(', '));
 const rejected=(schema,value)=>assert.ok(validate(schema,value).length>0,'Malformed boundary object was accepted: '+JSON.stringify(value).slice(0,200));
 const fixture=records.find(r=>r.kind==='configuration'&&r.data.compatibilityProfiles?.length).data,copy=()=>structuredClone(fixture);
 rejected(configs,{...fixture,undeclared_policy_flag:true});
 let bad=copy();bad.compatibilityProfiles[0].selector=42;rejected(configs,bad);
 bad=copy();bad.features.oidc='true';rejected(configs,bad);
 bad=copy();bad.features.scopes=[42];rejected(configs,bad);
 bad=copy();bad.features.undeclared_feature=true;rejected(configs,bad);
 rejected(messageSchema(contracts,'urn:corpo:crypto','verify').schema,{type:'urn:corpo:crypto',event:'verify',data:{keyRef:'corpo',jwt:'fixture'}});
 rejected(messageSchema(contracts,'urn:corpo:crypto','verify.ok').schema,{type:'urn:corpo:crypto',event:'verify.ok',data:{claims:{}}});
 assert.ok(browser({event:'google.callback',data:{requestId:'fixture',state:'state',browserBinding:'browser',code:'code',error:'access_denied'}}).length>0,'Malformed boundary object was accepted');
 const request={requestId:'fixture',client_id:'client',grant_type:'authorization_code',authMethod:'unsupported',authScheme:'Digest'};assert.deepEqual(validate(token,request),[]);
 rejected(token,{...request,authScheme:'Digest credential-text'});
 rejected(token,{...request,authScheme:'Bearer\r\nInjected: header'});
 return {counts,engines:[...engines].sort(),profiles:[...profiles].sort(),message_types:events.size,unobserved_message_types:contracts.messages.map(m=>m.processor+' / '+m.event).filter(key=>!events.has(key)),negative_checks:10};
}
assert.equal(faultChecks.length,hostTypes.length*6,'Every processor failure must be exercised through every runtime');
assert.ok(faultChecks.every(result=>result.profile==='oidc-dynamic'),'Unavailable processor evidence must execute the declared Dynamic profile');
assert.equal(auditChecks.length,hostTypes.length*2,'Audit acknowledgement and async rejection must run through every runtime');
assert.equal(timeoutChecks.length,hostTypes.length,'Nonreplying audit processors must time out through every runtime');
assert.equal(lateAuditChecks.length,hostTypes.length*2,'Late audit acknowledgements and rejections must run through every runtime');
const summary=validateRecords();
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/io-contract-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
assert.equal(fingerprint,initialFingerprint,'Sources changed during I/O validation; repeat against stable sources');
const escape=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/io-contract-compliance.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'" messages="'+summary.counts.message+'" message-types="'+summary.message_types+'" declared-message-types="'+contracts.messages.length+'" configurations="'+summary.counts.configuration+'" browser-inputs="'+summary.counts.browserInput+'" expected-invalid-browser-inputs="'+(summary.counts.rejectedBrowserInput||0)+'">'+summary.engines.flatMap(engine=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'"'+(c.id==='io-independent-processor-failures'?' profile="'+faultChecks.find(result=>result.engine===engine).profile+'"':'')+' status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+escape(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+escape(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
console.log('I/O contract boundary: '+summary.counts.message+' effect requests/replies and '+summary.counts.configuration+' configurations passed canonical XSD validation (sxml); '+summary.counts.browserInput+' browser input fixtures checked ('+(summary.counts.rejectedBrowserInput||0)+' malformed fixtures correctly rejected); '+summary.message_types+' message types covered');
if(summary.unobserved_message_types.length)console.log('I/O contract message types not exercised: '+summary.unobserved_message_types.join(', '));
