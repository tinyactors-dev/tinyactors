import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters as Adapters,hash,NOW} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {sxmlPath} from './toolchain.mjs';

execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd','scenarios/token-compliance.xml']);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/token-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const random=createTestEntropy('token-input/'+profile+'/'+engine);
 const adapters=new Adapters({seed:'token-effects/'+profile+'/'+engine}),host=new Type(adapters),driver=new Scenario(host,adapters),checks=[];
 driver.cfg=config(undefined,undefined,profile);
 const oidc=profile==='oidc-dynamic',originalScope=oidc?'openid mcp:read':'mcp:read';
 const applicableCases=cases.filter(c=>oidc?c.id!=='token-strict-oauth-profile':c.id!=='token-dynamic-scope-narrowing');
 const check=(name,condition)=>{assert.ok(condition,name);checks.push(name)};
 const start=async(chart,request)=>(await driver.start(chart,request)).response;
 const auth=client=>client.token_endpoint_auth_method==='none'?{client_id:client.client_id}:{client_id:client.client_id,authMethod:client.token_endpoint_auth_method,client_secret:client.client_secret};
 async function register(method='none',refresh=true){
  const result=await start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:method,grant_types:refresh?['authorization_code','refresh_token']:['authorization_code']});
  assert.equal(result.status,201);return result.body;
 }
 async function authorize(client,patch={}){
  const verifier=random(),request={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:originalScope,prompt:'consent',state:random(),...(oidc?{nonce:random()}:{}),code_challenge:hash(verifier),code_challenge_method:'S256',browserBinding:random(),flow:random(),...patch};
  const initial=await driver.start('authorize',request);assert.equal(initial.response.status,302);
  const google=authorizationURL(initial.response),code=adapters.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'));
  const consent=await driver.input(initial.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:request.browserBinding});assert.equal(consent.body.view,'consent');
  const accepted=await driver.input(initial.actor,'consent.submit',{csrf:consent.body.csrf,approve:true,browserBinding:request.browserBinding});assert.equal(accepted.status,302);
  return {code:authorizationURL(accepted).searchParams.get('code'),verifier,request};
 }
 const codeRequest=(client,grant)=>({grant_type:'authorization_code',...auth(client),code:grant.code,code_verifier:grant.verifier,redirect_uri:grant.request.redirect_uri});
 const exchange=(client,grant,patch={})=>start('token',{...codeRequest(client,grant),...patch});
 const refresh=(client,token,patch={})=>start('token',{grant_type:'refresh_token',...auth(client),refresh_token:token,...patch});
 const error=(result,value)=>result.status===400&&result.body.error===value;
 try{
  const publicClient=await register(),otherClient=await register(),basicClient=await register('client_secret_basic'),postClient=await register('client_secret_post'),codeOnly=await register('client_secret_basic',false);
  const malformedGrant=await authorize(publicClient);
  for(const [name,patch] of [
   ['missing grant type is invalid_request',{grant_type:undefined}],
   ['missing code is invalid_request',{code:undefined}],
   ['empty code is invalid_request',{code:''}],
   ['non-string code is invalid_request',{code:42}],
   ['missing verifier is invalid_request',{code_verifier:undefined}],
   ['empty verifier is invalid_request',{code_verifier:''}],
   ['non-string verifier is invalid_request',{code_verifier:42}],
  ])check(name,error(await exchange(publicClient,malformedGrant,patch),'invalid_request'));
  check('missing refresh token is invalid_request',error(await refresh(publicClient,undefined),'invalid_request'));
  check('empty refresh token is invalid_request',error(await refresh(publicClient,''),'invalid_request'));
  check('malformed attempts do not consume valid code',(await exchange(publicClient,malformedGrant)).status===200);
  check('authenticated code-only client cannot request refresh grant',error(await refresh(codeOnly,random()),'unauthorized_client'));
  check('unimplemented grant returns unsupported_grant_type',error(await start('token',{grant_type:'password',...auth(basicClient)}),'unsupported_grant_type'));
  const basicGrant=await authorize(basicClient),postGrant=await authorize(postClient);
  check('missing confidential credentials are invalid_client',error(await exchange(basicClient,basicGrant,{authMethod:undefined,client_secret:undefined}),'invalid_client'));
  const wrongBasic=await exchange(basicClient,basicGrant,{client_secret:'wrong'});
  check('bad Basic secret returns 401 with Basic challenge',wrongBasic.status===401&&wrongBasic.body.error==='invalid_client'&&wrongBasic.headers['WWW-Authenticate']==='Basic realm="corpo"');
  const wrongPost=await exchange(postClient,postGrant,{client_secret:'wrong'});
  check('bad POST secret has no HTTP challenge',error(wrongPost,'invalid_client')&&wrongPost.headers['WWW-Authenticate']===undefined);
  const unknown=await exchange(basicClient,basicGrant,{client_id:'unknown-client'});
  check('unknown Basic client returns the same authentication failure',unknown.status===401&&unknown.body.error==='invalid_client'&&unknown.headers['WWW-Authenticate']===wrongBasic.headers['WWW-Authenticate']);
  const boundGrant=await authorize(publicClient);
  check('code issued to another public client is invalid_grant',error(await exchange(otherClient,boundGrant),'invalid_grant'));
  check('code issued to another confidential client is invalid_grant',error(await exchange(postClient,basicGrant),'invalid_grant'));
  check('unknown authorization code is invalid_grant',error(await exchange(publicClient,boundGrant,{code:random()}),'invalid_grant'));
  check('mismatching verifier is invalid_grant',error(await exchange(publicClient,boundGrant,{code_verifier:random()}),'invalid_grant'));
  for(const client_id of [undefined,'']){
   const before=adapters.effects.length,result=await exchange(publicClient,boundGrant,{client_id}),effects=adapters.effects.slice(before);
   assert.ok(error(result,'invalid_client'),'Unauthenticated code requests require client_id');
   assert.equal(effects.some(e=>e.type==='urn:corpo:store'&&['codes','families','refresh'].includes(e.data.namespace)),false,'Missing client identifier cannot inspect or consume the code');
   assert.equal(effects.some(e=>e.type==='urn:corpo:crypto'&&e.event==='sign'),false);
  }
  check('Public code redemption requires client_id before grant lookup or consumption',true);
  const boundTokens=await exchange(publicClient,boundGrant);check('invalid binding attempts preserve the original code',boundTokens.status===200);
  const expiring=await authorize(publicClient);adapters.time=NOW+120;
  check('authorization code expires at its exact deadline',error(await exchange(publicClient,expiring),'invalid_grant'));adapters.time=NOW;
  const expiryDelegate=adapters.perform.bind(adapters);
  try{
   for(const phase of ['code hash','code lookup','verifier hash'])for(const elapsed of [0,1,2]){
    adapters.time=NOW;const fresh=await authorize(publicClient),key=hash(fresh.code);
    const [,stored]=await adapters.perform('urn:corpo:store','get',{namespace:'codes',key},'expiry-fixture');
    const expiry=stored.value.expires;adapters.time=expiry-1;let advanced=false;
    adapters.perform=async(type,event,data,session)=>{
     const reply=await expiryDelegate(type,event,data,session);
     if(!advanced&&(phase==='code hash'&&type==='urn:corpo:crypto'&&event==='hash'&&data.value===fresh.code||phase==='code lookup'&&type==='urn:corpo:store'&&event==='get'&&data.namespace==='codes'||phase==='verifier hash'&&type==='urn:corpo:crypto'&&event==='hash'&&data.value===fresh.verifier)){adapters.advance(elapsed);advanced=true;}
     return reply;
    };
    const before=adapters.effects.length,response=await exchange(publicClient,fresh),effects=adapters.effects.slice(before);
    assert.ok(advanced,phase+' must advance logical time before replying');
    if(elapsed===0)assert.equal(response.status,200,phase+' control before expiry must redeem');else{
     assert.ok(error(response,'invalid_grant'),phase+' at/after expiry must fail at admission');
     assert.equal(effects.some(e=>e.type==='urn:corpo:store'&&['cas','insert','put'].includes(e.event)&&['codes','families','refresh'].includes(e.data.namespace)),false,'Expired code must not consume or issue credentials');
     assert.equal(effects.some(e=>e.type==='urn:corpo:crypto'&&['sign','random'].includes(e.event)),false,'Expired code must not mint credentials');
     assert.equal(Object.hasOwn(response.body,'access_token'),false);assert.equal(Object.hasOwn(response.body,'refresh_token'),false);assert.equal(Object.hasOwn(response.body,'id_token'),false);
     const [,unchanged]=await expiryDelegate('urn:corpo:store','get',{namespace:'codes',key},'expiry-inspection');assert.equal(unchanged.value.consumed,false);
    }
    adapters.perform=expiryDelegate;
   }
  }finally{adapters.perform=expiryDelegate;adapters.time=NOW;}
  check('Code admission uses fresh time after code hash lookup and verifier hash',true);
  check('Codes expiring during validation cause no consumption or credential issuance',true);
  check('valid code replay is denied',error(await exchange(publicClient,boundGrant),'invalid_grant'));
  check('valid code replay revokes issued access and refresh family',(await driver.resource(boundTokens.body.access_token)).status===401&&error(await refresh(publicClient,boundTokens.body.refresh_token),'invalid_grant'));
  const racingGrant=await authorize(publicClient),raceIds=[driver.id(),driver.id()];
  for(const requestId of raceIds)await host.spawn('token',{cfg:driver.cfg,req:{requestId,...codeRequest(publicClient,racingGrant)}});
  await host.idle();const raceReplies=adapters.responses.filter(r=>raceIds.includes(r.requestId));
  check('concurrent code redemptions have exactly one success',raceReplies.length===2&&JSON.stringify(raceReplies.map(r=>r.status).sort())==='[200,400]');
  const grant=await authorize(publicClient),initial=await exchange(publicClient,grant);assert.equal(initial.status,200);
  const initialIdentity=await adapters.verifyJWT('corpo',initial.body.access_token);assert.ok(initialIdentity.valid);
  const ownerConsent=(await adapters.perform('urn:corpo:store','get',{namespace:'consents',key:initialIdentity.claims.sub+'|'+publicClient.client_id+'|'+driver.cfg.resource},'audience-scope-inspection'))[1];assert.ok(ownerConsent.found);
  const consentedScopes=new Set(ownerConsent.value.scope.split(' '));
  check('code token signs its intended audience and exactly the owner consented scope',initialIdentity.claims.aud===driver.cfg.resource&&initialIdentity.claims.scope===ownerConsent.value.scope&&initial.body.scope===ownerConsent.value.scope&&ownerConsent.value.scope===originalScope);
  check('refresh token cannot be used by another client',error(await refresh(otherClient,initial.body.refresh_token),'invalid_grant'));
  const confidentialTokens=await exchange(basicClient,basicGrant);assert.equal(confidentialTokens.status,200);
  check('confidential refresh token cannot be used by another authenticated client',error(await refresh(postClient,confidentialTokens.body.refresh_token),'invalid_grant'));
  check('unknown refresh token is invalid_grant',error(await refresh(publicClient,random()),'invalid_grant'));
  adapters.time=NOW+2592000;
  check('refresh token expires at its exact deadline',error(await refresh(basicClient,confidentialTokens.body.refresh_token),'invalid_grant'));adapters.time=NOW;
  check('refresh token cannot change resource',error(await refresh(publicClient,initial.body.refresh_token,{resource:'https://other.example/mcp'}),'invalid_target'));
  const scopeEscalation=await refresh(publicClient,initial.body.refresh_token,{scope:originalScope+' admin'});
  check('refresh token cannot escalate beyond consented scope',error(scopeEscalation,'invalid_scope'));
  check('scope escalation cannot mint any access identity or refresh token',scopeEscalation.body.access_token===undefined&&scopeEscalation.body.id_token===undefined&&scopeEscalation.body.refresh_token===undefined);
  let current=await refresh(publicClient,initial.body.refresh_token,oidc?{scope:'mcp:read'}:{});
  check('invalid refresh attempts do not consume the refresh token',current.status===200);
  const stored=(await adapters.perform('urn:corpo:store','get',{namespace:'refresh',key:hash(current.body.refresh_token)},'test-inspection'))[1].value;
  check('rotated refresh token retains the original consented scope',stored.scope===originalScope);
  const refreshedIdentity=await adapters.verifyJWT('corpo',current.body.access_token);
  check('refresh-issued access token binds the same audience with only requested consented scopes',refreshedIdentity.valid&&refreshedIdentity.claims.aud===driver.cfg.resource&&refreshedIdentity.claims.scope===current.body.scope&&refreshedIdentity.claims.scope===(oidc?'mcp:read':originalScope)&&refreshedIdentity.claims.scope.split(' ').every(scope=>consentedScopes.has(scope)));
  if(oidc){
   const narrowClaims=await adapters.verifyJWT('corpo',current.body.access_token);
   check('narrowed access token has only the requested scope',narrowClaims.valid&&narrowClaims.claims.scope==='mcp:read'&&current.body.scope==='mcp:read'&&!current.body.id_token);
   current=await refresh(publicClient,current.body.refresh_token,{scope:originalScope});
   check('rotated refresh can restore originally consented access scope',current.status===200&&current.body.scope===originalScope&&!!current.body.id_token);
  }
  const omitted=await refresh(publicClient,current.body.refresh_token);
  check('omitted refresh scope retains original grant scope',omitted.status===200&&omitted.body.scope===originalScope);
  const omittedIdentity=await adapters.verifyJWT('corpo',omitted.body.access_token);
  check('omitted refresh scope signs the original consent without widening its audience',omittedIdentity.valid&&omittedIdentity.claims.aud===driver.cfg.resource&&omittedIdentity.claims.scope===ownerConsent.value.scope&&omitted.body.scope===ownerConsent.value.scope);
  check('public client refresh rotates to a distinct token',omitted.body.refresh_token!==current.body.refresh_token);
  check('refresh reuse is denied',error(await refresh(publicClient,current.body.refresh_token),'invalid_grant'));
  check('refresh reuse revokes the newly issued access token',(await driver.resource(omitted.body.access_token)).status===401);
  check('refresh reuse revokes the latest refresh token',error(await refresh(publicClient,omitted.body.refresh_token),'invalid_grant'));
  const defaultAudienceScopes=oidc?['openid','mcp:read','openid mcp:read','openid offline_access','openid mcp:read offline_access']:['mcp:read'];
  for(const scope of defaultAudienceScopes){
   const defaultGrant=await authorize(publicClient,{scope});assert.equal(Object.hasOwn(defaultGrant.request,'resource'),false);
   assert.equal(Object.hasOwn(codeRequest(publicClient,defaultGrant),'resource'),false);
   const codeTokens=await exchange(publicClient,defaultGrant);assert.equal(codeTokens.status,200);
   const codeJWT=await adapters.verifyJWT('corpo',codeTokens.body.access_token);
   assert.ok(codeJWT.valid);assert.equal(codeJWT.claims.aud,driver.cfg.resource);assert.equal(codeJWT.claims.scope,scope);
   const refreshed=await refresh(publicClient,codeTokens.body.refresh_token);assert.equal(refreshed.status,200);
   const refreshJWT=await adapters.verifyJWT('corpo',refreshed.body.access_token);
   assert.ok(refreshJWT.valid);assert.equal(refreshJWT.claims.aud,driver.cfg.resource);assert.equal(refreshJWT.claims.scope,scope);
  }
  check('Supported scopes infer the configured default audience for code grants',true);
  check('Supported scopes retain the default audience on refresh without resource',true);
  const savedResourceConfig=driver.cfg;
  try{
   driver.cfg={...savedResourceConfig,resource:'https://alternate-configured.example/api'};
   const alternateGrant=await authorize(publicClient,{scope:originalScope});assert.equal(Object.hasOwn(alternateGrant.request,'resource'),false);
   const alternateCode=await exchange(publicClient,alternateGrant);assert.equal(alternateCode.status,200);
   const alternateCodeJWT=await adapters.verifyJWT('corpo',alternateCode.body.access_token);
   const alternateRefresh=await refresh(publicClient,alternateCode.body.refresh_token);assert.equal(alternateRefresh.status,200);
   const alternateRefreshJWT=await adapters.verifyJWT('corpo',alternateRefresh.body.access_token);
   check('An alternate configured default resource controls both signed grant audiences',alternateCodeJWT.valid&&alternateRefreshJWT.valid&&alternateCodeJWT.claims.aud===driver.cfg.resource&&alternateRefreshJWT.claims.aud===driver.cfg.resource&&driver.cfg.resource!==savedResourceConfig.resource);
  }finally{driver.cfg=savedResourceConfig;}
  const audienceGrant=await authorize(publicClient),otherResource='https://unrelated.example/resource';
  const redirectedCode=await exchange(publicClient,audienceGrant,{resource:otherResource});
  check('code exchange cannot redirect its access token audience',error(redirectedCode,'invalid_target')&&redirectedCode.body.access_token===undefined);
  const audienceCode=await exchange(publicClient,audienceGrant,{resource:driver.cfg.resource});assert.equal(audienceCode.status,200);
  const audienceCodeIdentity=await adapters.verifyJWT('corpo',audienceCode.body.access_token);
  check('code grant signs only the intended resource audience',audienceCodeIdentity.valid&&audienceCodeIdentity.claims.aud===driver.cfg.resource);
  const redirectedRefresh=await refresh(publicClient,audienceCode.body.refresh_token,{resource:otherResource});
  check('refresh exchange cannot redirect its access token audience',error(redirectedRefresh,'invalid_target')&&redirectedRefresh.body.access_token===undefined);
  const audienceRefresh=await refresh(publicClient,audienceCode.body.refresh_token,{resource:driver.cfg.resource});assert.equal(audienceRefresh.status,200);
  const audienceRefreshIdentity=await adapters.verifyJWT('corpo',audienceRefresh.body.access_token);
  check('refresh grant preserves the intended resource audience',audienceRefreshIdentity.valid&&audienceRefreshIdentity.claims.aud===driver.cfg.resource);
  check('intended resource accepts the issued code and refresh tokens',(await driver.resource(audienceCode.body.access_token)).status===200&&(await driver.resource(audienceRefresh.body.access_token)).status===200);
  const withAudience=aud=>adapters.jwt('corpo',{...audienceRefreshIdentity.claims,aud},'at+jwt');
  check('resource rejects a signed token for another scalar audience',(await driver.resource(withAudience(otherResource))).status===401);
  check('resource rejects a signed token for another singleton array audience',(await driver.resource(withAudience([otherResource]))).status===401);
  check('resource accepts a signed singleton array for its intended audience',(await driver.resource(withAudience([driver.cfg.resource]))).status===200);
  // Advance only the deterministic clock; exercise the actual token and resource charts.
  adapters.time=NOW+17;
  const lifetimeGrant=await authorize(publicClient),codeIssuedAt=adapters.now();
  const shortCode=await exchange(publicClient,lifetimeGrant);assert.equal(shortCode.status,200);
  const codeIdentity=await adapters.verifyJWT('corpo',shortCode.body.access_token);
  check('code grant advertises and signs a 300 second access lifetime',shortCode.body.expires_in===300&&codeIdentity.valid&&codeIdentity.claims.iat===codeIssuedAt&&codeIdentity.claims.exp===codeIssuedAt+300);
  adapters.advance(299);
  check('code grant access remains valid one second before expiry',(await driver.resource(shortCode.body.access_token)).status===200);
  adapters.advance(1);
  check('code grant access is rejected at its exact expiry',(await driver.resource(shortCode.body.access_token)).status===401);
  adapters.advance(73);
  const refreshIssuedAt=adapters.now(),shortRefresh=await refresh(publicClient,shortCode.body.refresh_token);assert.equal(shortRefresh.status,200);
  const refreshIdentity=await adapters.verifyJWT('corpo',shortRefresh.body.access_token);
  check('refresh grant starts a fresh signed 300 second access lifetime',shortRefresh.body.expires_in===300&&refreshIdentity.valid&&refreshIdentity.claims.iat===refreshIssuedAt&&refreshIdentity.claims.exp===refreshIssuedAt+300&&refreshIdentity.claims.exp>codeIdentity.claims.exp);
  adapters.advance(299);
  check('refresh grant access remains valid one second before expiry',(await driver.resource(shortRefresh.body.access_token)).status===200);
  adapters.advance(1);
  check('refresh grant access is rejected at its exact expiry',(await driver.resource(shortRefresh.body.access_token)).status===401);
  adapters.time=NOW;
  if(!oidc){
   const issued=adapters.responses.filter(r=>r.status===200&&r.body?.access_token);
   check('strict OAuth token requests do not require an OpenID nonce',malformedGrant.request.nonce===undefined&&issued.length>0);
   check('strict OAuth code and refresh responses never issue ID tokens',issued.every(r=>!Object.hasOwn(r.body,'id_token')));
   const identities=await Promise.all(issued.map(r=>adapters.verifyJWT('corpo',r.body.access_token)));
   check('strict OAuth access tokens contain only the MCP scope',identities.every(t=>t.valid&&t.claims.scope==='mcp:read'));
   const rejected=await start('authorize',{...malformedGrant.request,flow:random(),scope:'openid mcp:read'});
   check('strict OAuth issuer rejects OpenID scope',isAuthorizationNavigation(rejected)&&authorizationURL(rejected).searchParams.get('error')==='invalid_scope');
  }
  for(const c of applicableCases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing XML assertion '+name);
  for(const name of checks)assert.ok(applicableCases.some(c=>c.checks.includes(name)),'Undeclared XML assertion '+name);
  results.push({engine,profile,cases:applicableCases,checks});console.log(profile+' / '+engine+': '+checks.length+' token compliance assertions passed');
 }finally{adapters.time=NOW;await host.close();adapters.close()}
}
const esc=value=>String(value).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/token-compliance.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>r.cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
