import {actorRuntimes} from './testing/test-tools.mjs';
import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import {authorizationURL,isAuthorizationNavigation,startAfterSignIn} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {mkdtempSync,rmSync,writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {Adapters,config,random,hash} from './adapters.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {Scenario} from './exercise.mjs';
import {startServer} from './server.mjs';
import {sxmlPath} from './toolchain.mjs';
const sxml=sxmlPath();execFileSync(sxml,['validate','--schema','schemas/features.xsd','scenarios/profile-separation.xml']);
const cases=JSON.parse(execFileSync(sxml,['xquery','--context-item=scenarios/profile-separation.xml','--method=json','queries/profile-separation-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
function record(engine,kind,checks){const selected=cases.filter(c=>c.id.startsWith('profile-'+kind+'-'));for(const c of selected)for(const name of c.checks)assert.ok(checks.includes(name),'Unexecuted '+engine+' XML assertion '+name);for(const name of checks)assert.ok(selected.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);results.push(...selected.map(c=>({engine,...c})));console.log(engine+': '+checks.length+' '+kind+' profile separation checks passed');}
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const checks=[],check=(name,value)=>{assert.ok(value,engine+': '+name);checks.push(name)};
 const adapters=new Adapters(),host=new Host(adapters),driver=new Scenario(host,adapters);
 try{
  driver.cfg=config('https://strict.example',undefined,'oauth21');
  const registered=(await driver.start('register',{redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code']})).response;assert.equal(registered.status,201);const client=registered.body;
  check('Strict actor client scope is only mcp:read',client.scope==='mcp:read');
  const request=extra=>({client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:random(),browserBinding:random(),flow:random(),...extra});
  for(const scope of ['openid','openid mcp:read','offline_access']){const r=(await startAfterSignIn(driver,adapters,request({scope}))).response;assert.ok(isAuthorizationNavigation(r));assert.equal(authorizationURL(r).searchParams.get('error'),'invalid_scope');}
  check('Strict actors reject openid and offline_access authorization scopes',true);
  const badRegistration=(await driver.start('register',{redirect_uris:['https://rp.example/cb'],scope:'openid',token_endpoint_auth_method:'none'})).response;
  check('Strict actors reject registration of openid scope',badRegistration.status===400&&badRegistration.body.error==='invalid_client_metadata');
  for(const extra of [{code_challenge:undefined},{code_challenge_method:'plain'}]){const r=(await startAfterSignIn(driver,adapters,request({...extra,scope:'mcp:read'}))).response;assert.equal(authorizationURL(r).searchParams.get('error'),'invalid_request');}
  check('Strict actors require S256 PKCE before authentication',true);
  const implicit=(await driver.start('register',{redirect_uris:['https://rp.example/cb'],grant_types:['implicit'],response_types:['id_token'],token_endpoint_auth_method:'none'})).response;
  check('Strict actors reject implicit OIDC registration',implicit.status===400);
  const req=request(),started=await driver.start('authorize',req),upstream=authorizationURL(started.response);assert.equal(upstream.origin,'https://accounts.google.com');assert.equal(upstream.searchParams.get('scope'),'openid email');
  const code=adapters.issueGoogleCode(upstream.searchParams.get('nonce'),{},upstream.searchParams.get('code_challenge'));let response=await driver.input(started.actor,'google.callback',{state:upstream.searchParams.get('state'),code,browserBinding:req.browserBinding});assert.equal(response.body.view,'consent');assert.equal(response.body.scope,'mcp:read');
  response=await driver.input(started.actor,'consent.submit',{csrf:response.body.csrf,approve:true,browserBinding:req.browserBinding});const grant=authorizationURL(response).searchParams.get('code');assert.ok(grant);
  const tokens=(await driver.start('token',{grant_type:'authorization_code',code:grant,client_id:client.client_id,redirect_uri:client.redirect_uris[0],code_verifier:'v'.repeat(43)})).response;const access=await adapters.verifyJWT('corpo',tokens.body.access_token);
  check('Strict default scope code exchange yields an access token without an ID token',tokens.status===200&&tokens.body.scope==='mcp:read'&&tokens.body.id_token===undefined&&access.valid&&access.claims.scope==='mcp:read'&&access.claims.iss===driver.cfg.issuer);
  check('Strict OAuth access token authorizes the MCP actor',(await driver.resource(tokens.body.access_token)).status===200);
  driver.cfg=config('https://oidc.example',undefined,'oidc-dynamic');await driver.register();const oidcGrant=await driver.authorize();const oidcTokens=await driver.token(oidcGrant),identity=await adapters.verifyJWT('corpo',oidcTokens.body.id_token);assert.equal(oidcTokens.status,200);
  check('Explicit Dynamic actor code exchange still returns a valid ID token',identity.valid&&identity.claims.iss===driver.cfg.issuer&&identity.claims.nonce===oidcGrant.outerNonce);
  check('Protocol issuer isolation rejects a strict access token at the Dynamic actor',(await driver.resource(tokens.body.access_token)).status===401);
 }finally{await host.close();adapters.close()}
 record(engine,'actor',checks);
}
for(const actorRuntime of ['tinyactors','xstate']){
 const engine=actorRuntime==='tinyactors'?'tinyactors-embedded':'xstate',checks=[],check=(name,value)=>{assert.ok(value,engine+': '+name);checks.push(name)};
 const directory=mkdtempSync(join(tmpdir(),'profile-boundary-'));let strict,dynamic;
 try{
  strict=await startServer({port:0,authorizationProfile:'oauth21',actorRuntime,accountDatabase:join(directory,'accounts.sqlite'),database:join(directory,'strict.sqlite'),keyDirectory:join(directory,'strict-keys')});
  dynamic=await startServer({port:0,authorizationProfile:'oidc-dynamic',actorRuntime,accountDatabase:join(directory,'accounts.sqlite'),database:join(directory,'dynamic.sqlite'),keyDirectory:join(directory,'dynamic-keys')});
  const origin='https://browser-client.example';
  const discovery=await fetch(strict.origin+'/.well-known/oauth-authorization-server',{headers:{Origin:origin}}),metadata=await discovery.json();
  check('Strict RFC8414 metadata is a JSON CORS response for its exact issuer',discovery.status===200&&discovery.headers.get('content-type')==='application/json'&&discovery.headers.get('access-control-allow-origin')==='*'&&metadata.issuer===strict.origin);
  const oidcOnly=['userinfo_endpoint','subject_types_supported','id_token_signing_alg_values_supported','id_token_encryption_alg_values_supported','id_token_encryption_enc_values_supported','claims_parameter_supported','claims_supported','claims_locales_supported','acr_values_supported','request_parameter_supported','request_uri_parameter_supported','require_request_uri_registration','request_object_signing_alg_values_supported','request_object_encryption_alg_values_supported','request_object_encryption_enc_values_supported'];
  check('Strict metadata contains no OpenID-only declarations',oidcOnly.every(name=>!Object.hasOwn(metadata,name))&&JSON.stringify(metadata.scopes_supported)==='["mcp:read"]'&&JSON.stringify(metadata.response_types_supported)==='["code"]');
  const absent=await fetch(strict.origin+'/.well-known/openid-configuration');check('Strict OpenID configuration is not exposed',absent.status===404);
  const dynamicDiscovery=await fetch(dynamic.origin+'/.well-known/openid-configuration',{headers:{Origin:origin}}),oidc=await dynamicDiscovery.json();
  check('Dynamic Discovery remains a JSON CORS response for its exact issuer',dynamicDiscovery.status===200&&dynamicDiscovery.headers.get('content-type')==='application/json'&&dynamicDiscovery.headers.get('access-control-allow-origin')==='*'&&oidc.issuer===dynamic.origin&&oidc.userinfo_endpoint===dynamic.origin+'/userinfo');
  check('Dynamic Discovery advertises the supported OpenID capabilities',JSON.stringify(oidc.response_types_supported)==='["code","id_token","id_token token"]'&&oidc.scopes_supported.includes('openid')&&oidc.scopes_supported.includes('offline_access')&&oidc.id_token_signing_alg_values_supported.includes('RS256'));
  const jwksStrict=await fetch(strict.origin+'/jwks'),keysStrict=await jwksStrict.json(),jwksDynamic=await fetch(dynamic.origin+'/jwks'),keysDynamic=await jwksDynamic.json();
  check('Distinct issuers expose distinct verification keys as JSON',jwksStrict.status===200&&jwksDynamic.status===200&&jwksStrict.headers.get('content-type')==='application/json'&&jwksDynamic.headers.get('content-type')==='application/json'&&!keysStrict.keys.some(a=>keysDynamic.keys.some(b=>a.n===b.n&&a.e===b.e)));
  async function register(app,isOidc){const response=await fetch(app.origin+'/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:isOidc?['authorization_code','implicit']:['authorization_code'],response_types:isOidc?['code','id_token','id_token token']:['code']})});assert.equal(response.status,201);return response.json();}
  const strictClient=await register(strict,false),dynamicClient=await register(dynamic,true);
  async function authorize(app,client,{scope='mcp:read',type='code',challenge=true}={}){
   let cookie='';const verifier=random(),state='state +/% '+random(),nonce=random();const params={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:type,scope,state,...(scope.includes('openid')?{nonce}:{}),...(challenge?{code_challenge:hash(verifier),code_challenge_method:'S256'}:{})};
   const browse=async(url,options={})=>{const response=await fetch(url,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...options.headers}});if(response.headers.has('set-cookie'))cookie=response.headers.get('set-cookie').split(';')[0];return response;};
   let response=await browse(app.origin+'/authorize?'+new URLSearchParams(params));
   const initial=async()=>{let target=response.headers.get('location');if(!target){const html=await response.text();target=html.match(/<a rel="noreferrer" href="([^"]+)"/)[1].replaceAll('&amp;','&');}return{response,fields:Object.fromEntries(new URL(target).searchParams),verifier,state,nonce};};
   if(response.status!==302||new URL(response.headers.get('location')).origin!==app.origin)return initial();
   response=await browse(response.headers.get('location'));assert.equal(response.status,302);response=await browse(response.headers.get('location'));
   if(response.status===200){const html=await response.text(),flow=html.match(/name="flow" value="([^"]+)"/)[1],csrf=html.match(/name="csrf" value="([^"]+)"/)[1];response=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow,csrf,approve:'yes'})});}
   assert.equal(response.status,302);const location=new URL(response.headers.get('location')),fields=Object.fromEntries(location.hash?new URLSearchParams(location.hash.slice(1)):location.searchParams);assert.equal(fields.state,state);assert.equal(fields.iss,app.origin);return {response,fields,verifier,state,nonce};
  }
  async function exchange(app,client,grant){const response=await fetch(app.origin+'/token',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({grant_type:'authorization_code',client_id:client.client_id,redirect_uri:client.redirect_uris[0],code:grant.fields.code,code_verifier:grant.verifier})});return {response,body:await response.json()};}
  const rejected=await authorize(strict,strictClient,{scope:'openid mcp:read'});check('Strict HTTP authorization rejects OpenID requests with state preserved',rejected.fields.error==='invalid_scope'&&rejected.fields.state===rejected.state&&rejected.fields.code===undefined);
  const missingPkce=await authorize(strict,strictClient,{challenge:false});check('Strict HTTP authorization rejects missing PKCE',missingPkce.fields.error==='invalid_request');
  const strictGrant=await authorize(strict,strictClient),crossCode=await exchange(dynamic,dynamicClient,strictGrant);check('A strict authorization code cannot be redeemed at the Dynamic issuer',crossCode.response.status===400&&crossCode.body.error==='invalid_grant');
  const strictTokens=await exchange(strict,strictClient,strictGrant),strictAccess=await strict.adapters.verifyJWT('corpo',strictTokens.body.access_token);
  check('Strict HTTP code exchange succeeds with no ID token and no caching',strictTokens.response.status===200&&strictTokens.response.headers.get('content-type')==='application/json'&&strictTokens.response.headers.get('cache-control')==='no-store'&&strictTokens.response.headers.get('pragma')==='no-cache'&&strictTokens.body.id_token===undefined&&strictAccess.valid&&strictAccess.claims.iss===strict.origin&&strictAccess.claims.scope==='mcp:read');
  for(const method of ['GET','POST']){const response=await fetch(strict.origin+'/userinfo',{method,headers:{Authorization:'Bearer '+strictTokens.body.access_token}});assert.equal(response.status,404);}
  check('Strict UserInfo remains unavailable even with its valid access token',true);
  const dynamicGrant=await authorize(dynamic,dynamicClient,{scope:'openid mcp:read'}),dynamicTokens=await exchange(dynamic,dynamicClient,dynamicGrant),dynamicIdentity=await dynamic.adapters.verifyJWT('corpo',dynamicTokens.body.id_token);
  check('Dynamic HTTP code exchange yields a nonce-bound ID token',dynamicTokens.response.status===200&&dynamicIdentity.valid&&dynamicIdentity.claims.iss===dynamic.origin&&dynamicIdentity.claims.aud===dynamicClient.client_id&&dynamicIdentity.claims.nonce===dynamicGrant.nonce);
  const userinfo=await fetch(dynamic.origin+'/userinfo',{headers:{Authorization:'Bearer '+dynamicTokens.body.access_token}}),user=await userinfo.json();
  check('Dynamic UserInfo returns the ID token subject with JSON CORS headers',userinfo.status===200&&userinfo.headers.get('content-type')==='application/json'&&userinfo.headers.get('access-control-allow-origin')==='*'&&user.sub===dynamicIdentity.claims.sub);
  check('The shared account store preserves subject identity across separate issuers',strictAccess.claims.sub===dynamicIdentity.claims.sub);
  for(const type of ['id_token','id_token token']){const implicit=await authorize(dynamic,dynamicClient,{scope:'openid mcp:read',type}),identity=await dynamic.adapters.verifyJWT('corpo',implicit.fields.id_token);assert.equal(identity.valid,true);assert.equal(identity.claims.nonce,implicit.nonce);assert.equal(identity.claims.aud,dynamicClient.client_id);assert.equal(implicit.fields.code,undefined);assert.equal(Boolean(implicit.fields.access_token),type==='id_token token');}
  check('Dynamic HTTP implicit responses preserve both required ID token variants',true);
  const mcp=async(app,token)=>fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+token},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/list'})});
  const strictOwn=await mcp(strict,strictTokens.body.access_token),dynamicOwn=await mcp(dynamic,dynamicTokens.body.access_token),strictAtDynamic=await mcp(dynamic,strictTokens.body.access_token),dynamicAtStrict=await mcp(strict,dynamicTokens.body.access_token);
  check('Both issuers accept their own access tokens at the resource',strictOwn.status===200&&dynamicOwn.status===200);
  check('Distinct issuer keys and audiences reject cross-issuer resource tokens',strictAtDynamic.status===401&&dynamicAtStrict.status===401);
  const reused=await exchange(strict,strictClient,strictGrant);check('Strict protocol records retain one-use authorization code semantics',reused.response.status===400&&reused.body.error==='invalid_grant');
 }finally{if(strict)await strict.close();if(dynamic)await dynamic.close();rmSync(directory,{recursive:true,force:true});}
 record(engine,'http',checks);
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Profile sources changed during validation; rerun');
writeFileSync('evidence/profile-separation.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+r.checks.length+'">'+r.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+r.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>').join('')+'</t:results>');
