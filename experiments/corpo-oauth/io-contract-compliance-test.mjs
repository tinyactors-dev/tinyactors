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

// Observe the existing protocol scenarios at the public host/primitive boundary.
// Validation does not substitute a second implementation of protocol policy.
const schema=JSON.parse(readFileSync('messages.schema.json','utf8'));
const sxml=sxmlPath();
execFileSync(sxml,['validate','--schema','schemas/features.xsd','scenarios/io-contract-compliance.xml']);
const canonical=JSON.parse(execFileSync(sxml,['xquery','--context-item=contracts/messages.xml','--method=json','queries/contracts-json.xq'],{encoding:'utf8'}));
assert.deepEqual(schema,canonical,'Generated effect schema must match canonical XML exactly');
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

const validation=String.raw`
import json,sys
from collections import Counter
from jsonschema import Draft202012Validator
data=json.load(sys.stdin);schema=data['schema'];records=data['records']
Draft202012Validator.check_schema(schema)
messages={(p['properties']['type']['const'],p['properties']['event']['const']):Draft202012Validator(p) for p in schema['oneOf']}
import xml.etree.ElementTree as ET
# Each profile's scopes, in order, from the profiles document every configuration is compiled from.
profile_scopes={p.get('{http://www.w3.org/XML/1998/namespace}id'):[s.text for s in p.findall('{urn:corpo:profiles}scope')] for p in ET.parse('authorization-profiles.xml').getroot().findall('{urn:corpo:profiles}profile')}
assert profile_scopes['oauth21']==['mcp:read'] and profile_scopes['oidc-dynamic']==['openid','mcp:read','offline_access']
configs=Draft202012Validator(schema['$defs']['configuration']);browser=Draft202012Validator(schema['$defs']['browserInput'])
failures={};counts=Counter();events=Counter();engines=set();profiles=set();budget=set();hint_verify=False;configured_compat=False;browser_error=False;error_engines={}
for n,record in enumerate(records):
 kind=record['kind'];counts[kind]+=1
 try:
  if kind=='message':
   key=(record['type'],record['event']);validator=messages.get(key)
   if validator is None:raise ValueError('undeclared effect: '+str(key))
   validator.validate({k:record[k] for k in ['type','event','data']});events[key]+=1
   if record['event']=='error.communication':error_engines.setdefault(record['type'],set()).add(record.get('engine'))
   if record['type']=='urn:corpo:store' and record['data'].get('namespace')=='auth-budget':budget.add(record['event'])
   if key==('urn:corpo:crypto','verify') and record['data']['keyRef']=='corpo':hint_verify=True
  elif kind=='configuration':
   configs.validate(record['data']);engines.add(record['engine']);profiles.add(record['profile'])
   features=record['data']['features'];assert record['data']['scopes']==' '.join(features['scopes'])
   expected=profile_scopes[record['profile']];assert features['oidc'] is ('openid' in expected) and features['scopes']==expected
   if record['data'].get('compatibilityProfiles'):configured_compat=True
  elif kind=='browserInput':
   if record.get('expectedInvalid'):
    if browser.is_valid(record['data']):raise AssertionError('Ambiguous callback fixture passed its valid-input schema')
    counts['rejectedBrowserInput']+=1
   else:browser.validate(record['data'])
   if not record.get('expectedInvalid') and record['data']['data'].get('error'):browser_error=True
 except Exception as error:
  # Every invalid record is reported, once per distinct error, before the stage fails.
  failures.setdefault(kind+': '+str(error).split('\n')[0],n)
if failures:raise AssertionError(str(len(failures))+' distinct invalid I/O boundary records:\n'+'\n'.join('record '+str(n)+' / '+e for e,n in list(failures.items())[:60]))
import os
assert engines=={{'embedded':'tinyactors-embedded','cli':'tinyactors-cli','xstate':'xstate'}[name.strip()] for name in os.environ.get('CORPO_RUNTIMES','embedded').split(',')},engines
assert profiles=={'oauth21','oidc-dynamic','complete'},profiles
assert {'get','insert','cas'} <= budget,budget
assert hint_verify and configured_compat and browser_error
for key in [('urn:corpo:crypto','request-signature'),('urn:corpo:crypto','request-signature.ok'),('urn:corpo:crypto','jwt-decode'),('urn:corpo:crypto','verify.ok'),('urn:corpo:crypto','key-maintain'),('urn:corpo:store','collect-budget'),('urn:corpo:audit','compatibility.applied')]:assert events[key]>0,key
for processor in ['urn:corpo:authentication','urn:corpo:clock','urn:corpo:crypto','urn:corpo:store','urn:corpo:http','urn:corpo:audit']:assert error_engines.get(processor)==engines,(processor,error_engines.get(processor))
provider_messages={key for key in messages if key[0] not in ('urn:corpo:client','urn:corpo:platform')}  # client charts' and their device platform's messages are the lab's (lab-client-test.mjs, lab-mcp-client-test.mjs, lab-final-flows-test.mjs)
assert set(events)==provider_messages,'Declared message types not exercised: '+str(provider_messages-set(events))
def rejected(validator,value):
 try:validator.validate(value)
 except Exception:return
 raise AssertionError('Malformed boundary object was accepted')
fixture=next(r['data'] for r in records if r['kind']=='configuration' and r['data'].get('compatibilityProfiles'))
rejected(configs,{**fixture,'undeclared_policy_flag':True})
bad=json.loads(json.dumps(fixture));bad['compatibilityProfiles'][0]['selector']=42;rejected(configs,bad)
bad=json.loads(json.dumps(fixture));bad['features']['oidc']='true';rejected(configs,bad)
bad=json.loads(json.dumps(fixture));bad['features']['scopes']=[42];rejected(configs,bad)
bad=json.loads(json.dumps(fixture));bad['features']['undeclared_feature']=True;rejected(configs,bad)
rejected(messages[('urn:corpo:crypto','verify')],{'type':'urn:corpo:crypto','event':'verify','data':{'keyRef':'corpo','jwt':'fixture'}})
rejected(messages[('urn:corpo:crypto','verify.ok')],{'type':'urn:corpo:crypto','event':'verify.ok','data':{'claims':{}}})
rejected(browser,{'event':'google.callback','data':{'requestId':'fixture','state':'state','browserBinding':'browser','code':'code','error':'access_denied'}})
token=Draft202012Validator(schema['$defs']['tokenRequest'])
request={'requestId':'fixture','client_id':'client','grant_type':'authorization_code','authMethod':'unsupported','authScheme':'Digest'};token.validate(request)
rejected(token,{**request,'authScheme':'Digest credential-text'})
rejected(token,{**request,'authScheme':'Bearer\r\nInjected: header'})
print(json.dumps({'counts':dict(counts),'engines':sorted(engines),'profiles':sorted(profiles),'message_types':len(events),'unobserved_message_types':[' / '.join(key) for key in messages if key not in events],'negative_checks':10}))
`;
assert.equal(faultChecks.length,hostTypes.length*6,'Every processor failure must be exercised through every runtime');
assert.ok(faultChecks.every(result=>result.profile==='oidc-dynamic'),'Unavailable processor evidence must execute the declared Dynamic profile');
assert.equal(auditChecks.length,hostTypes.length*2,'Audit acknowledgement and async rejection must run through every runtime');
assert.equal(timeoutChecks.length,hostTypes.length,'Nonreplying audit processors must time out through every runtime');
assert.equal(lateAuditChecks.length,hostTypes.length*2,'Late audit acknowledgements and rejections must run through every runtime');
const summary=JSON.parse(execFileSync('python3',['-c',validation],{input:JSON.stringify({schema,records}),encoding:'utf8',maxBuffer:1024*1024}));
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/io-contract-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
assert.equal(fingerprint,initialFingerprint,'Sources changed during I/O validation; repeat against stable sources');
const escape=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/io-contract-compliance.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'" messages="'+summary.counts.message+'" message-types="'+summary.message_types+'" declared-message-types="'+schema.oneOf.length+'" configurations="'+summary.counts.configuration+'" browser-inputs="'+summary.counts.browserInput+'" expected-invalid-browser-inputs="'+(summary.counts.rejectedBrowserInput||0)+'">'+summary.engines.flatMap(engine=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'"'+(c.id==='io-independent-processor-failures'?' profile="'+faultChecks.find(result=>result.engine===engine).profile+'"':'')+' status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+escape(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+escape(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
console.log('I/O contract boundary: '+summary.counts.message+' effect requests/replies and '+summary.counts.configuration+' configurations passed canonical JSON Schema validation; '+summary.counts.browserInput+' browser input fixtures checked ('+(summary.counts.rejectedBrowserInput||0)+' malformed fixtures correctly rejected); '+summary.message_types+' message types covered');
if(summary.unobserved_message_types.length)console.log('I/O contract message types not exercised: '+summary.unobserved_message_types.join(', '));
