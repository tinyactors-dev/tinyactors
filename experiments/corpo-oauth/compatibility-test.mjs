import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,signInFirst,startAfterSignIn} from './testing/authorization-navigation.mjs';
import { XStateHost } from './xstate-runtime.mjs';
import assert from 'node:assert/strict';
import { writeFileSync } from 'node:fs';
import {execFileSync} from 'node:child_process';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
import { compatibilityProfiles } from './compatibility-config.mjs';
import {DeterministicAdapters as Adapters,hash} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy} from './testing/scenario-config.mjs';
import { CLIHost,EmbeddedHost } from './hosts.mjs';
import { Scenario } from './exercise.mjs';
const checks=[];
for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const random=createTestEntropy('compatibility-input/'+engine);
 const audits=[],adapters=new Adapters({seed:'compatibility-effects/'+engine,onAudit:e=>audits.push(e)}),host=new Type(adapters),driver=new Scenario(host,adapters);
 try{
  driver.cfg=config(undefined,undefined,'oauth21');
  await driver.register();const client=(await adapters.perform('urn:corpo:store','get',{namespace:'clients',key:driver.clientId},'test-inspection'))[1].value;
  const peer={...client,client_id:'legacy-mcp-client'};await adapters.perform('urn:corpo:store','insert',{namespace:'clients',key:peer.client_id,value:peer},'test-inspection');
  const makeReq=()=>({client_id:peer.client_id,redirect_uri:peer.redirect_uris[0],response_type:'code',prompt:'consent',scope:'mcp:read profile',resource:driver.cfg.resource,code_challenge:hash(random()),code_challenge_method:'S256',state:random(),browserBinding:random(),flow:random()});
  const strict=await startAfterSignIn(driver,adapters,makeReq());assert.equal(authorizationURL(strict.response).searchParams.get('error'),'invalid_scope');
  driver.cfg.compatibilityProfiles=compatibilityProfiles().map(p=>({...p,enabled:true}));
  const allowed=await driver.start('authorize',makeReq());assert.ok(allowed.response.headers.Location.startsWith(driver.cfg.googleAuthorization));
  assert.ok(audits.some(e=>e.profile==='legacy-extra-scope' && e.peer===peer.client_id));
  assert.ok(audits.some(e=>e.profile==='upstream-advertised-scope-rejected'));
  assert.equal(authorizationURL(allowed.response).searchParams.get('scope'),'openid');
  // An erroneous request also goes to the sign-in first (docs/PLAN.md decision 12): the allowed one reaches consent after it.
  assert.equal((await signInFirst(driver,adapters,allowed)).body.view,'consent');
  const ordinary=await startAfterSignIn(driver,adapters,{...makeReq(),client_id:driver.clientId});assert.equal(authorizationURL(ordinary.response).searchParams.get('error'),'invalid_scope');
  const expired=compatibilityProfiles().map(p=>({...p,enabled:true,expires:'2020-01-01'}));driver.cfg.compatibilityProfiles=expired;
  const expiry=await startAfterSignIn(driver,adapters,makeReq());assert.equal(authorizationURL(expiry.response).searchParams.get('error'),'invalid_scope');
  driver.cfg.compatibilityProfiles=compatibilityProfiles().map(p=>({...p,enabled:true}));
  const legacy={...client,client_id:'legacy-oauth20-client'};await adapters.perform('urn:corpo:store','insert',{namespace:'clients',key:legacy.client_id,value:legacy},'test-inspection');driver.clientId=legacy.client_id;
  const grant=await driver.authorize({oauthOnly:true});
  const omitted=driver.tokenRequest(grant);delete omitted.redirect_uri;
  assert.equal((await driver.start('token',omitted)).response.status,400);
  assert.equal((await driver.token(grant)).status,200);
  assert.ok(audits.some(e=>e.profile==='oauth20-token-redirect'));
  checks.push({engine,status:'passed',checks:['strict default','exact client selector','scope narrowing only','explicit upstream scope override','audit attribution','expired profile rejected','legacy redirect URI enforcement']});
  console.log(engine+': compatibility isolation, expiry, audit and legacy redirect binding passed');
 }finally{await host.close();adapters.close()}
}
writeFileSync('evidence/compatibility-results.xml','<t:results xmlns:t="urn:corpo:tests" profile="oauth21" fingerprint="'+fingerprint+'">'+checks.map(r=>'<t:result scenario="compatibility-peer-policy" engine="'+r.engine+'" profile="oauth21" status="passed" assertions="'+r.checks.length+'">'+r.checks.map(n=>'<t:check>'+n+'</t:check>').join('')+'</t:result>').join('')+'</t:results>');
