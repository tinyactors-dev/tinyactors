import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters,hash,NOW} from './testing/deterministic-adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {sxmlPath} from './toolchain.mjs';
const source='scenarios/revocation-policy.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+source,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const[engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const adapters=new DeterministicAdapters({seed:'revocation/'+profile}),host=new Type(adapters),driver=new Scenario(host,adapters),checks=[];driver.cfg=config(undefined,undefined,profile);
 const check=(name,condition)=>{assert.ok(condition,name);checks.push(name)};
 const start=async(chart,request)=>(await driver.start(chart,request)).response;
 const auth=client=>({client_id:client.client_id,...(client.client_secret?{client_secret:client.client_secret,authMethod:'client_secret_basic'}:{})});
 const store=(namespace,key,value)=>adapters.perform('urn:corpo:store','put',{namespace,key,value},'fixture-setup');
 const read=async(namespace,key)=>(await adapters.perform('urn:corpo:store','get',{namespace,key},'fixture-inspect'))[1].value;
 async function register(method='client_secret_basic'){const r=await start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:method});assert.equal(r.status,201);return r.body}
 async function issue(client,patch={}){
  const family=adapters.random(),refresh=adapters.random(),claims={iss:driver.cfg.issuer,aud:driver.cfg.resource,sub:'user_opaque_fixture',client_id:client.client_id,jti:adapters.random(),sid:family,iat:NOW,exp:NOW+600,scope:'mcp:read',...patch};
  await store('families',family,{client_id:client.client_id,revoked:false});
  await store('refresh',hash(refresh),{family,client_id:client.client_id,consumed:false,expires:NOW+600,subject:claims.sub,resource:driver.cfg.resource,scope:claims.scope});
  return{family,refresh,access:adapters.jwt('corpo',claims,'at+jwt'),claims};
 }
 const introspect=(client,token,extra={})=>start('introspect',{...auth(client),token,...extra});
 const revoke=(client,token,extra={})=>start('revoke',{...auth(client),token,...extra});
 try{
  const owner=await register(),other=await register(),publicClient=await register('none');
  for(const endpoint of ['revoke','introspect'])for(const token of [undefined,'',null,42]){const r=await start(endpoint,{...auth(owner),token});assert.equal(r.status,400);assert.equal(r.body.error,'invalid_request')}
  check('Both endpoints require a nonempty string token after successful client authentication',true);
  const initial=await issue(owner);
  const defaultDeniedBefore=adapters.effects.length;
  assert.deepEqual((await introspect(owner,initial.access)).body,{active:false},'Owning a token is not an introspection resource permission');
  assert.equal(adapters.effects.slice(defaultDeniedBefore).some(e=>e.type==='urn:corpo:store'&&e.event==='get'&&['refresh','families'].includes(e.data.namespace)),false,'Default-denied callers cannot query token state');
  driver.cfg={...driver.cfg,introspectionClientIds:[owner.client_id]};
  check('Introspection requires an explicit trusted resource caller grant instead of DCR ownership',true);

  for(const endpoint of ['revoke','introspect']){
   const bad=await start(endpoint,{...auth(owner),client_secret:'wrong',token:initial.access});assert.equal(bad.status,401);assert.equal(bad.body.error,'invalid_client');assert.match(bad.headers['WWW-Authenticate'],/^Basic /);
   assert.equal((await read('families',initial.family)).revoked,false);
  }
  check('Invalid confidential credentials cannot inspect or revoke token state',true);
  assert.equal((await introspect(publicClient,initial.access)).status,401);
  check('Introspection requires an authenticated confidential caller',true);
  for(const token of [initial.access,initial.refresh]){const active=await introspect(owner,token);assert.equal(active.status,200);assert.equal(active.body.active,true);assert.equal(active.body.scope,'mcp:read');assert.equal(active.body.client_id,owner.client_id);assert.equal(active.body.token_type,'Bearer');assert.equal(active.body.exp,NOW+600);assert.equal(active.body.sub,initial.claims.sub);assert.equal(active.body.aud,driver.cfg.resource);assert.equal(active.body.iss,driver.cfg.issuer);assert.equal(typeof active.body.active,'boolean');assert.equal(active.headers['Cache-Control'],'no-store')}
  check('Active access and refresh tokens return a Boolean active field and correctly typed scope client type expiry subject audience issuer',true);
  const fractional=await issue(owner,{exp:NOW+600.75});
  const fractionalAccess=(await introspect(owner,fractional.access)).body;assert.equal(fractionalAccess.active,true);assert.equal(Object.hasOwn(fractionalAccess,'exp'),false);
  const fractionalRefreshRecord=await read('refresh',hash(fractional.refresh));await store('refresh',hash(fractional.refresh),{...fractionalRefreshRecord,expires:NOW+600.75});
  const fractionalRefresh=(await introspect(owner,fractional.refresh)).body;assert.equal(fractionalRefresh.active,true);assert.equal(Object.hasOwn(fractionalRefresh,'exp'),false);
  for(const claims of [fractionalAccess,fractionalRefresh]){assert.equal(Object.hasOwn(claims,'iat'),false);assert.equal(Object.hasOwn(claims,'nbf'),false)}
  const fractionalBoundary=await issue(owner,{exp:NOW+0.75});
  const boundaryActive=(await introspect(owner,fractionalBoundary.access)).body;assert.equal(boundaryActive.active,true);assert.equal(Object.hasOwn(boundaryActive,'exp'),false);
  adapters.time=NOW+1;assert.deepEqual((await introspect(owner,fractionalBoundary.access)).body,{active:false});adapters.time=NOW;


  for(const token of [initial.access,initial.refresh]){
   assert.deepEqual((await introspect(other,token)).body,{active:false});
   const response=await revoke(other,token);assert.equal(response.status,200);assert.equal(response.body,'');
   assert.equal((await read('families',initial.family)).revoked,false);
  }
  check('Cross-client token queries disclose only inactive and revocation cannot alter another client family',true);
  const resourceCaller=await register(),savedACL=driver.cfg;
  try{
   driver.cfg={...driver.cfg,introspectionClientIds:[owner.client_id,resourceCaller.client_id]};
   for(const token of [initial.access,initial.refresh]){const r=await introspect(resourceCaller,token);assert.equal(r.body.active,true);assert.equal(r.body.client_id,owner.client_id);assert.equal(r.body.aud,driver.cfg.resource);}
   const wrong=await issue(owner,{aud:'https://other.example/resource'});
   assert.deepEqual((await introspect(resourceCaller,wrong.access)).body,{active:false});
   const record=await read('refresh',hash(wrong.refresh));await store('refresh',hash(wrong.refresh),{...record,resource:'https://other.example/resource'});
   assert.deepEqual((await introspect(resourceCaller,wrong.refresh)).body,{active:false});
   driver.cfg={...driver.cfg,introspectionClientIds:[owner.client_id]};
   assert.deepEqual((await introspect(resourceCaller,initial.access)).body,{active:false});
  }finally{driver.cfg=savedACL;}
  check('Trusted resource callers can inspect other client grants only for their configured resource',true);

  for(const hint of ['refresh_token','access_token','unknown_hint']){
   assert.equal((await introspect(owner,initial.access,{token_type_hint:hint})).body.active,true);
   assert.equal((await introspect(owner,initial.refresh,{token_type_hint:hint})).body.active,true);
  }
  check('Introspection ignores wrong and unknown hints while checking both supported token types',true);
  for(const hint of ['refresh_token','access_token','unknown_hint'])for(const kind of ['refresh','access']){
   const grant=await issue(owner),token=grant[kind];const response=await revoke(owner,token,{token_type_hint:hint});assert.equal(response.status,200);assert.equal(response.body,'');
   assert.equal((await read('families',grant.family)).revoked,true);assert.deepEqual((await introspect(owner,grant.access)).body,{active:false});assert.deepEqual((await introspect(owner,grant.refresh)).body,{active:false});
  }
  check('Revocation supports access and refresh tokens despite wrong or unknown hints',true);
  check('Revoking either token invalidates every token in its authorization family',true);
  const grant=await issue(owner);await revoke(owner,grant.refresh);
  for(const token of [grant.refresh,grant.access,'unknown-opaque-token','broken.jwt.token']){
   const response=await revoke(owner,token);assert.equal(response.status,200);assert.equal(response.body,'');assert.deepEqual(response.headers,{'Cache-Control':'no-store'});
   const inactive=await introspect(owner,token);assert.equal(inactive.status,200);assert.deepEqual(inactive.body,{active:false});assert.equal(inactive.headers['Cache-Control'],'no-store');
  }
  check('Unknown and already revoked tokens receive indistinguishable successful empty revocation responses',true);
  check('Authorized inactive unknown and revoked introspection requests succeed with only active false',true);
  const expired=await issue(owner,{exp:NOW-1}),future=await issue(owner,{nbf:NOW+100}),wrongAudience=await issue(owner,{aud:'https://other.example/resource'}),wrongIssuer=await issue(owner,{iss:'https://other.example'});
  for(const token of [expired.access,future.access,wrongAudience.access,wrongIssuer.access])assert.deepEqual((await introspect(owner,token)).body,{active:false});
  const tampered=initial.access.split('.');tampered[2]=(tampered[2][0]==='A'?'B':'A')+tampered[2].slice(1);assert.deepEqual((await introspect(owner,tampered.join('.'))).body,{active:false});
  const expiredRefresh=await issue(owner);const refreshRecord=await read('refresh',hash(expiredRefresh.refresh));await store('refresh',hash(expiredRefresh.refresh),{...refreshRecord,expires:NOW-1});assert.deepEqual((await introspect(owner,expiredRefresh.refresh)).body,{active:false});
  const consumed=await issue(owner);const consumedRecord=await read('refresh',hash(consumed.refresh));await store('refresh',hash(consumed.refresh),{...consumedRecord,consumed:true});assert.deepEqual((await introspect(owner,consumed.refresh)).body,{active:false});
  check('Introspection checks signature issuer audience expiry not-before refresh consumption and revocation',true);
  check('Inactive responses never disclose token claims credentials or the reason for inactivity',true);
  const timeDelegate=adapters.perform.bind(adapters),timeConfig=driver.cfg;
  driver.cfg={...driver.cfg,authAttemptsPerMinute:10000};
  try{
   for(const phase of ['verify','family'])for(const elapsed of [0,1,2]){
    adapters.time=NOW;
    const fresh=await issue(owner,{exp:NOW+1});let advanced=false;
    adapters.perform=async(type,event,data,session)=>{
     const reply=await timeDelegate(type,event,data,session);
     if(!advanced&&(phase==='verify'&&type==='urn:corpo:crypto'&&event==='verify'||phase==='family'&&type==='urn:corpo:store'&&event==='get'&&data.namespace==='families')){adapters.advance(elapsed);advanced=true;}
     return reply;
    };
    const response=await introspect(owner,fresh.access);
    assert.ok(advanced,phase+' must advance time before its reply');assert.equal(response.status,200);
    if(elapsed===0)assert.equal(response.body.active,true);else assert.deepEqual(response.body,{active:false},phase+' must deny at and after expiry');
    for(const temporal of [{nbf:NOW+1},{iat:NOW+61}]){
     adapters.time=NOW;advanced=false;
     const eligible=await issue(owner,temporal),result=await introspect(owner,eligible.access);
     assert.ok(advanced);assert.equal(result.status,200);
     if(elapsed===0)assert.deepEqual(result.body,{active:false});else assert.equal(result.body.active,true,phase+' must evaluate eligibility after asynchronous work');
    }
    adapters.perform=timeDelegate;
   }
   check('Introspection evaluates access expiration at admission after signature and family replies',true);
   check('Introspection evaluates not-before and issued-at eligibility at admission',true);
   for(const expiry of [NOW+1,NOW+0.75])for(const elapsed of [0,1,2]){
    adapters.time=NOW;const fresh=await issue(owner),record=await read('refresh',hash(fresh.refresh));
    await store('refresh',hash(fresh.refresh),{...record,expires:expiry});let advanced=false;
    adapters.perform=async(type,event,data,session)=>{const reply=await timeDelegate(type,event,data,session);if(!advanced&&type==='urn:corpo:store'&&event==='get'&&data.namespace==='families'){adapters.advance(elapsed);advanced=true;}return reply;};
    const result=await introspect(owner,fresh.refresh);assert.ok(advanced);assert.equal(result.status,200);
    if(elapsed===0){assert.equal(result.body.active,true);assert.equal(Object.hasOwn(result.body,'exp'),Number.isInteger(expiry));if(Number.isInteger(expiry))assert.equal(result.body.exp,expiry);}else assert.deepEqual(result.body,{active:false});
    adapters.perform=timeDelegate;
   }
   check('Introspection evaluates integer and fractional refresh expiration after family replies',true);
   adapters.time=NOW;
   for(const patch of [{exp:undefined},{exp:'later'},{exp:null},{exp:Infinity},{iat:undefined},{iat:'later'},{iat:null},{nbf:'later'},{nbf:null}]){
    const fresh=await issue(owner,patch),before=adapters.effects.length,result=await introspect(owner,fresh.access);
    assert.equal(result.status,200);assert.deepEqual(result.body,{active:false});
    assert.equal(adapters.effects.slice(before).some(effect=>effect.type==='urn:corpo:store'&&effect.event==='get'&&effect.data.namespace==='families'),false,'Malformed access dates must not reach family lookup');
   }
   const original=await issue(owner),parts=original.access.split('.');parts[2]=(parts[2][0]==='A'?'B':'A')+parts[2].slice(1);
   const before=adapters.effects.length,tampered=await introspect(owner,parts.join('.'));assert.deepEqual(tampered.body,{active:false});
   assert.equal(adapters.effects.slice(before).some(effect=>effect.type==='urn:corpo:store'&&effect.event==='get'&&effect.data.namespace==='families'),false);
   for(const expires of [undefined,'later',null,Infinity,-Infinity,NaN]){
    const fresh=await issue(owner),record=await read('refresh',hash(fresh.refresh));await store('refresh',hash(fresh.refresh),{...record,expires});
    const before=adapters.effects.length,result=await introspect(owner,fresh.refresh);assert.equal(result.status,200);assert.deepEqual(result.body,{active:false});
    assert.equal(adapters.effects.slice(before).some(effect=>effect.type==='urn:corpo:store'&&effect.event==='get'&&effect.data.namespace==='families'),false,'Malformed refresh expiration must not reach family lookup');
   }
   check('Introspection rejects invalid signatures and malformed dates before family lookup without disclosing claims',true);
  }finally{adapters.perform=timeDelegate;adapters.time=NOW;driver.cfg=timeConfig;}
  const rawHints=[undefined,'access_token','refresh_token','unknown_hint','ACCESS_TOKEN','access_token refresh_token','refresh_token&token=other','x'.repeat(8192)];
  const tokenLookups=effects=>effects.filter(effect=>effect.type==='urn:corpo:store'&&effect.event==='get'&&['refresh','families'].includes(effect.data.namespace)).map(effect=>effect.data.namespace);
  for(const kind of ['unknown','access','refresh']){
   const hintClient=await register('none');
   for(const [index,hint] of rawHints.entries()){
    const material=kind==='unknown'?null:await issue(hintClient),token=material?material[kind]:'unissued-hint-probe';
    const before=adapters.effects.length,result=await driver.start('revoke',{...auth(hintClient),token,...(hint===undefined?{}:{token_type_hint:hint})}),effects=adapters.effects.slice(before);
    assert.equal(result.req.token_type_hint,hint,'Raw token hint must enter the chart unchanged');
    assert.equal(result.response.status,200);assert.equal(result.response.body,'');
    const expectedTokenLookups=kind==='unknown'?['refresh']:kind==='access'?['families']:['refresh','families'];
    assert.deepEqual(tokenLookups(effects),expectedTokenLookups,kind+' hint case '+index+' must not add token lookups');
    assert.deepEqual(effects.filter(effect=>effect.type==='urn:corpo:store'&&effect.event==='get').map(effect=>effect.data.namespace),['clients','auth-budget',...expectedTokenLookups],kind+' hint case '+index+' must not add other database lookups');
    assert.deepEqual(effects.filter(effect=>effect.type==='urn:corpo:crypto'&&['verify','hash'].includes(effect.event)).map(effect=>effect.event),kind==='access'?['verify']:['verify','hash']);
    if(material)assert.equal((await read('families',material.family)).revoked,true);
   }
  }
  check('Raw token type hints cannot amplify revocation token lookup work',true);
  const limitedClient=await register('none'),ordinaryConfig=driver.cfg;
  try{
   driver.cfg={...ordinaryConfig,authAttemptsPerMinute:2};
   for(const hint of ['unknown_hint',rawHints.at(-1)]){const response=await revoke(limitedClient,'unissued-quota-probe',{token_type_hint:hint});assert.equal(response.status,200)}
   const before=adapters.effects.length,denied=await revoke(limitedClient,'unissued-quota-probe',{token_type_hint:'refresh_token&token=other'}),effects=adapters.effects.slice(before);
   assert.equal(denied.status,400);assert.equal(denied.body.error,'invalid_client');assert.deepEqual(tokenLookups(effects),[]);
   assert.deepEqual(effects.filter(effect=>effect.type==='urn:corpo:store'&&effect.event==='get').map(effect=>effect.data.namespace),['clients','auth-budget']);
   assert.equal(effects.some(effect=>effect.type==='urn:corpo:crypto'&&['verify','hash'].includes(effect.event)),false,'Denied quota must prevent token verification and lookup');
  }finally{driver.cfg=ordinaryConfig;}
  check('Changing token hints cannot bypass the revocation client attempt quota',true);
  const publicGrant=await issue(publicClient);assert.equal((await revoke(publicClient,publicGrant.refresh)).status,200);assert.equal((await read('families',publicGrant.family)).revoked,true);
  check('Public clients can revoke their own refresh tokens without a client secret',true);
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing XML assertion '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,profile});console.log(profile+' / '+engine+': '+checks.length+' revocation and introspection policy checks passed');
 }finally{await host.close();adapters.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during validation');
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/revocation-policy.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
