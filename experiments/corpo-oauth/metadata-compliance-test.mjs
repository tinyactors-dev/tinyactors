import {isNavigation,navigationTarget} from './testing/http-navigation.mjs';
import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import {isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import http from 'node:http';
import {createPublicKey,verify,constants} from 'node:crypto';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {hash,random,config} from './adapters.mjs';
import {sxmlPath} from './toolchain.mjs';
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/metadata-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const results=[];
const sharedScenarioIds=new Set(['metadata-oauth-core','metadata-profile-separation','metadata-access-token-signing-discovery','metadata-registration-json-unescaping','metadata-registration-case-comparison']);
const selectedCases=result=>cases.filter(c=>result.suite==='shared'?sharedScenarioIds.has(c.id):!sharedScenarioIds.has(c.id));
const foreign='https://browser-client.example';
const noCache=r=>r.headers.get('cache-control')==='no-store'&&r.headers.get('pragma')==='no-cache';
function verifyAdvertisedAccessToken(jwt,jwks,issuer){
 const parts=jwt.split('.');assert.equal(parts.length,3);
 const header=JSON.parse(Buffer.from(parts[0],'base64url')),claims=JSON.parse(Buffer.from(parts[1],'base64url'));
 assert.equal(header.alg,'RS256');assert.equal(header.typ,'at+jwt');assert.equal(typeof header.kid,'string');
 const matches=jwks.keys.filter(key=>key.kid===header.kid);assert.equal(matches.length,1);
 const key=createPublicKey({key:matches[0],format:'jwk'});
 return verify('RSA-SHA256',Buffer.from(parts[0]+'.'+parts[1]),{key,padding:constants.RSA_PKCS1_PADDING},Buffer.from(parts[2],'base64url'))&&claims.iss===issuer;
}
for(const actorRuntime of ['tinyactors','xstate'])for(const authorizationProfile of ['oidc-dynamic']){
 const app=await startServer({port:0,actorRuntime,authorizationProfile,fixtureAuthTimeAvailable:true});const checks=[];
 const check=(name,condition)=>{assert.ok(condition,authorizationProfile+' / '+actorRuntime+' / '+name);checks.push(name)};
 let cookie='';
 async function browse(url,options={}){const r=await fetch(url,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...options.headers}});if(r.headers.has('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0];return r}
 try{
  const configuration=await fetch(app.origin+'/.well-known/openid-configuration',{headers:{Origin:foreign}});
  check('OIDC configuration is a cross-origin JSON 200 response',configuration.status===200&&configuration.headers.get('content-type')==='application/json'&&configuration.headers.get('access-control-allow-origin')==='*');
  const metadata=await configuration.json();
  const oauthResponse=await fetch(app.origin+'/.well-known/oauth-authorization-server',{headers:{Origin:foreign}});
  check('OAuth metadata is a cross-origin JSON 200 response',oauthResponse.status===200&&oauthResponse.headers.get('content-type')==='application/json'&&oauthResponse.headers.get('access-control-allow-origin')==='*');
  assert.deepEqual(await oauthResponse.json(),metadata);
  check('Discovery documents identify the exact configured issuer',metadata.issuer===app.origin);
  check('Published provider endpoints are bound to the configured issuer',['authorization_endpoint','token_endpoint','userinfo_endpoint','registration_endpoint','jwks_uri','revocation_endpoint','introspection_endpoint'].every(name=>metadata[name]===app.origin+'/'+({authorization_endpoint:'authorize',token_endpoint:'token',userinfo_endpoint:'userinfo',registration_endpoint:'register',jwks_uri:'jwks',revocation_endpoint:'revoke',introspection_endpoint:'introspect'}[name])));
  check('All published arrays contain at least one member',Object.values(metadata).every(value=>!Array.isArray(value)||value.length>0));
  const dynamic=authorizationProfile==='oidc-dynamic';
  check('Response types match the declared provider profile',JSON.stringify(metadata.response_types_supported)===JSON.stringify(dynamic?['code','id_token','id_token token']:['code']));
  check('Grant types match the declared provider profile',JSON.stringify(metadata.grant_types_supported)===JSON.stringify(dynamic?['authorization_code','refresh_token','implicit']:['authorization_code','refresh_token']));
  check('Response modes match the declared provider profile',JSON.stringify(metadata.response_modes_supported)===JSON.stringify(dynamic?['query','fragment','form_post']:['query','form_post']));
  check('Request Object flags and algorithms match the declared provider profile',metadata.request_parameter_supported===dynamic&&metadata.request_uri_parameter_supported===dynamic&&metadata.require_request_uri_registration===dynamic&&(dynamic?JSON.stringify(metadata.request_object_signing_alg_values_supported)==='["none","RS256"]':!Object.hasOwn(metadata,'request_object_signing_alg_values_supported')));
  check('OpenID and supported scopes are advertised as strings',metadata.scopes_supported.includes('openid')&&JSON.stringify(metadata.scopes_supported)===JSON.stringify(config(app.origin,undefined,authorizationProfile).scopes.split(' '))&&metadata.scopes_supported.every(s=>typeof s==='string'&&s.length>0));
  check('Public subjects and RS256 ID token signatures are advertised',JSON.stringify(metadata.subject_types_supported)==='["public"]'&&JSON.stringify(metadata.id_token_signing_alg_values_supported)==='["RS256"]');
  check('Client authentication methods and S256 are advertised',JSON.stringify(metadata.token_endpoint_auth_methods_supported)==='["none","client_secret_basic","client_secret_post"]'&&JSON.stringify(metadata.code_challenge_methods_supported)==='["S256"]');
  check('Supported authentication context and claims flags are accurately typed',JSON.stringify(metadata.acr_values_supported)==='["0"]'&&metadata.claims_parameter_supported===false&&metadata.claims_supported.includes('sub')&&metadata.claims_supported.every(s=>typeof s==='string'));
  const keysResponse=await fetch(metadata.jwks_uri,{headers:{Origin:foreign}});const keys=await keysResponse.json();
  check('JWKS supports cross-origin GET without browser credentials',keysResponse.status===200&&keysResponse.headers.get('access-control-allow-origin')==='*'&&!keysResponse.headers.has('access-control-allow-credentials'));
  check('JWKS publishes only public RSA signing material',Array.isArray(keys.keys)&&keys.keys.length>0&&keys.keys.every(k=>k.kty==='RSA'&&k.use==='sig'&&k.alg==='RS256'&&typeof k.kid==='string'&&typeof k.n==='string'&&typeof k.e==='string'&&!['d','p','q','dp','dq','qi','oth','k'].some(member=>Object.hasOwn(k,member)))&&new Set(keys.keys.map(k=>k.kid)).size===keys.keys.length);
  for(const path of ['/.well-known/openid-configuration','/.well-known/oauth-authorization-server','/jwks']){
   const preflight=await fetch(app.origin+path,{method:'OPTIONS',headers:{Origin:foreign,'Access-Control-Request-Method':'GET'}});assert.equal(preflight.status,204);assert.equal(preflight.headers.get('access-control-allow-origin'),'*');
  }
  check('Discovery and JWKS preflight agree with cross-origin GET',true);
  for(const path of ['/revoke','/introspect']){
   const direct=await fetch(app.origin+path,{method:'POST',headers:{Origin:foreign,'Content-Type':'application/x-www-form-urlencoded'},body:'client_id=unknown&token=unknown'});
   assert.notEqual(direct.status,403);assert.equal(direct.headers.get('access-control-allow-origin'),'*');
  }
  check('Other directly accessed endpoints retain CORS on errors',true);
  const protectedResponse=await fetch(app.origin+'/.well-known/oauth-protected-resource/mcp',{headers:{Origin:foreign}});
  check('Protected resource metadata remains cross-origin accessible',protectedResponse.status===200&&protectedResponse.headers.get('access-control-allow-origin')==='*');
  const registration=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json',Origin:foreign},body:JSON.stringify({redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token']})});
  assert.equal(registration.status,201);check('Registration credentials are returned with no-store and no-cache',noCache(registration));const client=await registration.json();
  const verifier=random(),state=random(),nonce=random();
  const parameters=new URLSearchParams({client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'openid mcp:read',code_challenge:hash(verifier),code_challenge_method:'S256',nonce,state});
  let r=await browse(metadata.authorization_endpoint+'?'+parameters,{headers:{Origin:foreign}});
  check('Authorization navigation omits CORS and forbids caching',isAuthorizationNavigation(r)&&!r.headers.has('access-control-allow-origin')&&noCache(r));
  r=await browse(r.headers.get('location'));check('Google fixture redirect forbids caching',isAuthorizationNavigation(r)&&noCache(r));
  r=await browse(r.headers.get('location'));const consent=await r.text();check('Consent page forbids caching',r.status===200&&noCache(r));
  const flow=consent.match(/name="flow" value="([^"]+)"/)[1],csrf=consent.match(/name="csrf" value="([^"]+)"/)[1];
  r=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow,csrf,approve:'yes'})});
  check('Authorization code response forbids caching',isAuthorizationNavigation(r)&&noCache(r));
  const callback=new URL(r.headers.get('location'));assert.equal(callback.searchParams.get('state'),state);
  const token=await fetch(metadata.token_endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded',Origin:foreign},body:new URLSearchParams({grant_type:'authorization_code',client_id:client.client_id,redirect_uri:client.redirect_uris[0],code:callback.searchParams.get('code'),code_verifier:verifier})});
  check('Successful token responses forbid caching',token.status===200&&noCache(token));const tokens=await token.json();
  const identity=await app.adapters.verifyJWT('corpo',tokens.id_token);
  check('ID token issuer and advertised signature match discovery',identity.valid&&identity.claims.iss===metadata.issuer&&identity.header.alg===metadata.id_token_signing_alg_values_supported[0]&&identity.claims.aud===client.client_id&&identity.claims.nonce===nonce&&identity.claims.acr==='0');
  check('Required ID token claims are supplied without fabricating optional authentication time',['iss','sub','aud','exp','iat'].every(name=>Object.hasOwn(identity.claims,name))&&typeof identity.claims.iat==='number'&&typeof identity.claims.exp==='number'&&!Object.hasOwn(identity.claims,'auth_time'));
  const timedRegistration=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://timed-rp.example/callback'],token_endpoint_auth_method:'none',require_auth_time:true})});
  assert.equal(timedRegistration.status,201);const timedClient=await timedRegistration.json(),timedVerifier=random(),timedNonce=random();
  const timedParameters=new URLSearchParams({client_id:timedClient.client_id,redirect_uri:timedClient.redirect_uris[0],response_type:'code',scope:'openid mcp:read',prompt:'consent',code_challenge:hash(timedVerifier),code_challenge_method:'S256',nonce:timedNonce});
  let timedConsent=await browse(metadata.authorization_endpoint+'?'+timedParameters),essentialRequested=false;
  for(let hop=0;isAuthorizationNavigation(timedConsent)&&hop<4;hop++){
   const location=new URL(timedConsent.headers.get('location'));
   if(location.pathname==='/__mock/google'){const claims=JSON.parse(location.searchParams.get('claims')||'{}');essentialRequested=claims.id_token?.auth_time?.essential===true;}
   timedConsent=await browse(location);
  }
  assert.equal(timedConsent.status,200);const timedHTML=await timedConsent.text(),timedFlow=timedHTML.match(/name="flow" value="([^"]+)"/),timedCSRF=timedHTML.match(/name="csrf" value="([^"]+)"/);assert.ok(timedFlow&&timedCSRF);
  const timedApproval=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow:timedFlow[1],csrf:timedCSRF[1],approve:'yes'})});assert.equal(timedApproval.status,302);
  const timedCode=new URL(timedApproval.headers.get('location')).searchParams.get('code');
  const timedToken=await fetch(metadata.token_endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({grant_type:'authorization_code',client_id:timedClient.client_id,redirect_uri:timedClient.redirect_uris[0],code:timedCode,code_verifier:timedVerifier})});assert.equal(timedToken.status,200);const timedTokens=await timedToken.json(),timedIdentity=await app.adapters.verifyJWT('corpo',timedTokens.id_token);
  check('Advertised authentication time has a requested provider evidence witness',essentialRequested&&timedIdentity.valid&&typeof timedIdentity.claims.auth_time==='number'&&timedIdentity.claims.auth_time<=timedIdentity.claims.iat&&timedIdentity.claims.nonce===timedNonce);
  check('Advertised claim names have actual conditional issuance witnesses',metadata.claims_supported.every(name=>Object.hasOwn(identity.claims,name)||Object.hasOwn(timedIdentity.claims,name)));
  check('Revocation authentication discovery matches public Basic and POST processing',JSON.stringify(metadata.revocation_endpoint_auth_methods_supported)==='["none","client_secret_basic","client_secret_post"]');
  check('Introspection authentication discovery excludes public and JWT methods',JSON.stringify(metadata.introspection_endpoint_auth_methods_supported)==='["client_secret_basic","client_secret_post"]'&&!Object.hasOwn(metadata,'introspection_endpoint_auth_signing_alg_values_supported')&&!Object.hasOwn(metadata,'revocation_endpoint_auth_signing_alg_values_supported'));
  for(const method of metadata.revocation_endpoint_auth_methods_supported){
   const rr=await fetch(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://endpoint-auth.example/cb'],token_endpoint_auth_method:method})});assert.equal(rr.status,201);const registeredEndpointClient=await rr.json(),endpointClient=method==='none'?timedClient:registeredEndpointClient;
   const fields={client_id:endpointClient.client_id,token:method==='none'?timedTokens.access_token:'unknown-token'},headers={'Content-Type':'application/x-www-form-urlencoded'};
   if(method==='client_secret_basic')headers.Authorization='Basic '+Buffer.from(encodeURIComponent(endpointClient.client_id)+':'+encodeURIComponent(endpointClient.client_secret)).toString('base64');
   else if(method==='client_secret_post')fields.client_secret=endpointClient.client_secret;
   const revoke=await fetch(metadata.revocation_endpoint,{method:'POST',headers,body:new URLSearchParams(fields)});assert.equal(revoke.status,200);if(method==='none'){const revoked=await fetch(metadata.userinfo_endpoint,{headers:{Authorization:'Bearer '+timedTokens.access_token}});assert.equal(revoked.status,401);}
   const introspect=await fetch(metadata.introspection_endpoint,{method:'POST',headers,body:new URLSearchParams(fields)}),body=await introspect.json();
   if(method==='none'){assert.equal(introspect.status,401);assert.equal(body.error,'invalid_client')}else{assert.equal(introspect.status,200);assert.equal(body.active,false)}
  }
  check('Advertised revocation and introspection methods have endpoint witnesses',true);
  for(const endpoint of [metadata.revocation_endpoint,metadata.introspection_endpoint]){
   const rejected=await fetch(endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded',Authorization:'Bearer unsupported-fixture-credential'},body:new URLSearchParams({client_id:client.client_id,token:'unknown-token'})});
   const text=await rejected.text();assert.equal(rejected.status,401);assert.equal(JSON.parse(text).error,'invalid_client');assert.ok(!text.includes('unsupported-fixture-credential'));
  }
  check('Unadvertised HTTP authentication methods are rejected without credential disclosure',true);

  const info=await fetch(metadata.userinfo_endpoint,{headers:{Authorization:'Bearer '+tokens.access_token,Origin:foreign}});
  check('Direct client endpoints allow cross-origin registration token and UserInfo requests',[registration,token,info].every(r=>r.headers.get('access-control-allow-origin')==='*'));
  check('Successful UserInfo responses forbid caching',info.status===200&&noCache(info));const user=await info.json();
  check('UserInfo and ID token share a public subject',typeof user.sub==='string'&&user.sub===identity.claims.sub);
  const badToken=await fetch(metadata.token_endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({grant_type:'authorization_code',client_id:client.client_id,code:'invalid',code_verifier:verifier})});
  check('Token errors forbid caching',badToken.status===400&&noCache(badToken));
  const parseError=await fetch(metadata.token_endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'client_id=a&client_id=b'});
  check('Adapter transport errors forbid caching',parseError.status===400&&noCache(parseError));
  const badInfo=await fetch(metadata.userinfo_endpoint,{headers:{Authorization:'Bearer invalid'}});check('UserInfo errors forbid caching',badInfo.status===401&&noCache(badInfo));
  const refresh=await fetch(metadata.token_endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({grant_type:'refresh_token',client_id:client.client_id,refresh_token:tokens.refresh_token})});
  const rotated=await refresh.json();check('Advertised refresh grant redeems and rotates a refresh token',refresh.status===200&&typeof rotated.access_token==='string'&&typeof rotated.refresh_token==='string'&&rotated.refresh_token!==tokens.refresh_token);
  for(const mode of metadata.response_modes_supported){
   const modeParameters=new URLSearchParams(parameters);modeParameters.set('response_mode',mode);
   const response=await browse(metadata.authorization_endpoint+'?'+modeParameters);
   if(mode==='form_post'){assert.equal(response.status,200);const html=await response.text();assert.ok(html.includes('action="https://rp.example/callback"')&&html.includes('name="code"')&&html.includes('name="iss"'));}
   else {assert.equal(response.status,302);const target=new URL(response.headers.get('location'));assert.ok((mode==='fragment'?new URLSearchParams(target.hash.slice(1)):target.searchParams).has('code'));}
  }
  check('Advertised response modes are exercised over HTTP',true);
  const pairwise=await fetch(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://rp.example/callback'],subject_type:'pairwise'})});
  check('Unadvertised pairwise subjects are rejected at registration',pairwise.status===400&&(await pairwise.json()).error==='invalid_client_metadata');
  const requestObject=Buffer.from(JSON.stringify({alg:'none'})).toString('base64url')+'.'+Buffer.from(JSON.stringify({client_id:client.client_id,response_type:'code',scope:'openid mcp:read'})).toString('base64url')+'.';
  const objectParameters=new URLSearchParams(parameters);objectParameters.set('request',requestObject);
  const objectResponse=await browse(metadata.authorization_endpoint+'?'+objectParameters);assert.ok(await isNavigation(objectResponse));
  const objectError=(await navigationTarget(objectResponse)).searchParams.get('error');
  check('Request Object discovery flags agree with endpoint handling',dynamic?objectError===null:objectError==='request_not_supported');
  const uriParameters=new URLSearchParams(parameters);uriParameters.set('request_uri','https://unregistered.example/request.jwt');
  const uriResponse=await browse(metadata.authorization_endpoint+'?'+uriParameters);assert.ok(await isNavigation(uriResponse));
  check('Registered Request URI requirement is enforced',(await navigationTarget(uriResponse)).searchParams.get('error')===(dynamic?'invalid_request_uri':'request_uri_not_supported'));
  const badParameters=new URLSearchParams(parameters);badParameters.set('response_type','code token');const authorizationError=await browse(metadata.authorization_endpoint+'?'+badParameters);
  check('Authorization errors forbid caching',await isNavigation(authorizationError)&&noCache(authorizationError)&&(await navigationTarget(authorizationError)).searchParams.has('error'));
  const mcp=await fetch(app.origin+'/mcp',{method:'POST',headers:{Origin:foreign,'Content-Type':'application/json'},body:'{}'});check('MCP origin rejection remains enforced',mcp.status===403);
  const wrongHost=await new Promise(resolve=>{const q=http.request(app.origin+'/.well-known/openid-configuration',{method:'OPTIONS',headers:{Host:'evil.example',Origin:foreign}},res=>{res.resume();resolve(res.statusCode)});q.end()});check('Host rejection precedes CORS preflight',wrongHost===400);
  for(const method of ['client_secret_basic','client_secret_post']){
   const label=method==='client_secret_basic'?'Basic':'POST';
   const registered=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json',Origin:foreign},body:JSON.stringify({client_name:label+' offline scope witness',redirect_uris:['https://confidential.example/callback'],token_endpoint_auth_method:method,grant_types:['authorization_code','refresh_token']})});
   assert.equal(registered.status,201);const confidential=await registered.json();
   check(label+' client registration preserves the advertised authentication method',confidential.token_endpoint_auth_method===method&&typeof confidential.client_id==='string'&&typeof confidential.client_secret==='string'&&confidential.client_secret.length>0);
   const offlineScope='openid mcp:read offline_access',offlineVerifier=random(),offlineNonce=random(),offlineState=random();
   const request=new URLSearchParams({client_id:confidential.client_id,redirect_uri:confidential.redirect_uris[0],response_type:'code',scope:offlineScope,prompt:'consent',code_challenge:hash(offlineVerifier),code_challenge_method:'S256',nonce:offlineNonce,state:offlineState});
   let consentResponse=await browse(metadata.authorization_endpoint+'?'+request);
   for(let redirects=0;isAuthorizationNavigation(consentResponse)&&redirects<3;redirects++){
    const destination=consentResponse.headers.get('location');assert.ok(destination?.startsWith(app.origin+'/'),'Offline grant must not bypass consent');consentResponse=await browse(destination);
   }
   const consentHtml=await consentResponse.text();
   const offlineFlow=consentHtml.match(/name="flow" value="([^"]+)"/),offlineCsrf=consentHtml.match(/name="csrf" value="([^"]+)"/);
   check(label+' offline authorization displays explicit scope consent',consentResponse.status===200&&!!offlineFlow&&!!offlineCsrf&&consentHtml.includes('Access: '+offlineScope));
   const approved=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow:offlineFlow[1],csrf:offlineCsrf[1],approve:'yes'})});
   assert.equal(approved.status,302);const offlineCallback=new URL(approved.headers.get('location'));assert.equal(offlineCallback.origin,'https://confidential.example');assert.equal(offlineCallback.searchParams.get('state'),offlineState);assert.equal(offlineCallback.searchParams.get('iss'),metadata.issuer);assert.ok(offlineCallback.searchParams.get('code'));
   const authenticate=form=>{
    const fields={client_id:confidential.client_id,...form},headers={'Content-Type':'application/x-www-form-urlencoded',Origin:foreign};
    if(method==='client_secret_basic')headers.Authorization='Basic '+Buffer.from(encodeURIComponent(confidential.client_id)+':'+encodeURIComponent(confidential.client_secret)).toString('base64');
    else fields.client_secret=confidential.client_secret;
    return {method:'POST',headers,body:new URLSearchParams(fields)};
   };
   const codeResponse=await fetch(metadata.token_endpoint,authenticate({grant_type:'authorization_code',code:offlineCallback.searchParams.get('code'),redirect_uri:confidential.redirect_uris[0],code_verifier:offlineVerifier}));
   const offlineTokens=await codeResponse.json();
   check(label+' authenticated code exchange succeeds',codeResponse.status===200&&typeof offlineTokens.access_token==='string'&&typeof offlineTokens.refresh_token==='string'&&typeof offlineTokens.id_token==='string');
   const access=await app.adapters.verifyJWT('corpo',offlineTokens.access_token),idToken=await app.adapters.verifyJWT('corpo',offlineTokens.id_token);
   const granted=scope=>typeof scope==='string'&&JSON.stringify(scope.split(' ').sort())===JSON.stringify(offlineScope.split(' ').sort());
   check(label+' granted scopes retain openid mcp:read and offline_access',granted(offlineTokens.scope)&&access.valid&&access.header.typ==='at+jwt'&&granted(access.claims.scope)&&access.claims.client_id===confidential.client_id&&access.claims.iss===metadata.issuer&&access.claims.aud===app.origin+'/mcp');
   check(label+' ID token validates issuer audience nonce and subject for offline grant',idToken.valid&&idToken.claims.iss===metadata.issuer&&idToken.claims.aud===confidential.client_id&&idToken.claims.nonce===offlineNonce&&typeof idToken.claims.sub==='string'&&idToken.claims.sub.length>0&&idToken.claims.sub===access.claims.sub);
   const refreshResponse=await fetch(metadata.token_endpoint,authenticate({grant_type:'refresh_token',refresh_token:offlineTokens.refresh_token}));const fresh=await refreshResponse.json(),freshAccess=await app.adapters.verifyJWT('corpo',fresh.access_token);
   check(label+' refresh grant authenticates and retains offline scopes',refreshResponse.status===200&&typeof fresh.refresh_token==='string'&&fresh.refresh_token!==offlineTokens.refresh_token&&granted(fresh.scope)&&freshAccess.valid&&granted(freshAccess.claims.scope)&&freshAccess.claims.client_id===confidential.client_id&&freshAccess.claims.sub===idToken.claims.sub);
   const silentRequest=new URLSearchParams(request);silentRequest.set('prompt','none');
   const silent=await browse(metadata.authorization_endpoint+'?'+silentRequest);
   check(label+' offline scopes still require consent after prior approval',isAuthorizationNavigation(silent)&&new URL(silent.headers.get('location')).searchParams.get('error')==='consent_required');
  }
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared metadata assertion '+name);
  results.push({engine:actorRuntime==='tinyactors'?'tinyactors-embedded':'xstate',profile:authorizationProfile,suite:'oidc',checks});
  console.log(actorRuntime+' / '+authorizationProfile+': '+checks.length+' HTTP metadata/cache compliance checks passed');
 }finally{await app.close()}
}
for(const actorRuntime of ['tinyactors','xstate'])for(const authorizationProfile of ['oauth21','oidc-dynamic']){
 const app=await startServer({port:0,actorRuntime,authorizationProfile});const checks=[],cacheResponses=[],oidc=authorizationProfile==='oidc-dynamic';let cookie='',upstreamScope=null;
 const check=(name,condition)=>{assert.ok(condition,authorizationProfile+' / '+actorRuntime+' / '+name);checks.push(name)};
 async function browse(url,options={}){const r=await fetch(url,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...options.headers}});if(r.headers.has('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0];cacheResponses.push(r);return r}
 try{
  const response=await fetch(app.origin+'/.well-known/oauth-authorization-server',{headers:{Origin:foreign}});const metadata=await response.json();
  const configured=config(app.origin,undefined,authorizationProfile),scope=oidc?'openid mcp:read offline_access':'mcp:read';
  check('Canonical profile scopes and OIDC capability are projected consistently',configured.features.oidc===oidc&&JSON.stringify(configured.features.scopes)===JSON.stringify(oidc?['openid','mcp:read','offline_access']:['mcp:read'])&&configured.scopes===scope);
  check('RFC8414 metadata is an issuer-bound cross-origin JSON response',response.status===200&&response.headers.get('content-type')==='application/json'&&response.headers.get('access-control-allow-origin')==='*'&&metadata.issuer===app.origin);
  check('RFC8414 endpoint URLs match configured issuer',['authorization_endpoint','token_endpoint','registration_endpoint','jwks_uri','revocation_endpoint','introspection_endpoint'].every(name=>metadata[name]===app.origin+'/'+({authorization_endpoint:'authorize',token_endpoint:'token',registration_endpoint:'register',jwks_uri:'jwks',revocation_endpoint:'revoke',introspection_endpoint:'introspect'}[name])));
  check('RFC8414 scopes response grants modes and PKCE match the profile',JSON.stringify(metadata.scopes_supported)===JSON.stringify(configured.features.scopes)&&JSON.stringify(metadata.response_types_supported)===JSON.stringify(oidc?['code','id_token','id_token token']:['code'])&&JSON.stringify(metadata.grant_types_supported)===JSON.stringify(oidc?['authorization_code','refresh_token','implicit']:['authorization_code','refresh_token'])&&JSON.stringify(metadata.response_modes_supported)===JSON.stringify(oidc?['query','fragment','form_post']:['query','form_post'])&&JSON.stringify(metadata.code_challenge_methods_supported)==='["S256"]');
  check('RFC8414 advertises only implemented client authentication methods',JSON.stringify(metadata.token_endpoint_auth_methods_supported)==='["none","client_secret_basic","client_secret_post"]');
  check('RFC8414 metadata arrays are nonempty',Object.values(metadata).every(v=>!Array.isArray(v)||v.length>0));
  const keysResponse=await fetch(metadata.jwks_uri,{headers:{Origin:foreign}}),keys=await keysResponse.json();
  check('RFC8414 JWKS is browser-readable public signature material',keysResponse.status===200&&keysResponse.headers.get('access-control-allow-origin')==='*'&&Array.isArray(keys.keys)&&keys.keys.length>0&&keys.keys.every(k=>k.kty==='RSA'&&k.alg==='RS256'&&k.use==='sig'&&typeof k.n==='string'&&typeof k.e==='string'&&!['d','p','q','dp','dq','qi','oth','k'].some(n=>Object.hasOwn(k,n))));
  const oauthMembers=['issuer','authorization_endpoint','token_endpoint','registration_endpoint','jwks_uri','response_types_supported','grant_types_supported','code_challenge_methods_supported','token_endpoint_auth_methods_supported','revocation_endpoint_auth_methods_supported','introspection_endpoint_auth_methods_supported','scopes_supported','revocation_endpoint','introspection_endpoint','response_modes_supported','authorization_response_iss_parameter_supported','client_id_metadata_document_supported'];
  const oidcMembers=['userinfo_endpoint','claims_parameter_supported','request_parameter_supported','request_uri_parameter_supported','require_request_uri_registration','request_object_signing_alg_values_supported','acr_values_supported','claims_supported','subject_types_supported','id_token_signing_alg_values_supported'];
  check('OpenID metadata declarations follow the canonical profile',oidc?oidcMembers.every(n=>Object.hasOwn(metadata,n)):JSON.stringify(Object.keys(metadata).sort())===JSON.stringify(oauthMembers.sort()));
  const oidcDiscovery=await fetch(app.origin+'/.well-known/openid-configuration');
  check('OpenID configuration route exists only on the Dynamic provider',oidc?oidcDiscovery.status===200:oidcDiscovery.status===404);
  const publishedOIDC=oidc?await oidcDiscovery.json():null;
  if(oidc)assert.deepEqual(publishedOIDC,metadata,'All values shared by OAuth metadata and OIDC discovery must agree');
  check('Issuer and signing key location agree across every enabled discovery method',metadata.issuer===app.origin&&metadata.jwks_uri===app.origin+'/jwks'&&(oidc?publishedOIDC.issuer===metadata.issuer&&publishedOIDC.jwks_uri===metadata.jwks_uri:oidcDiscovery.status===404));
  for(const path of ['/.well-known/openid-configuration','/userinfo'])for(const method of ['GET','POST','OPTIONS']){
   const endpoint=await fetch(app.origin+path,{method,headers:{Origin:foreign}});
   const expected=oidc?(method==='OPTIONS'?204:path==='/userinfo'?401:method==='GET'?200:404):404;
   assert.equal(endpoint.status,expected);
  }
  check('OpenID route method and CORS handling follow the canonical profile',true);
  for(const forbiddenScope of ['openid','offline_access']){
   const registered=await fetch(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://boundary.example/callback'],scope:forbiddenScope})});
   const body=await registered.json();assert.equal(registered.status,oidc?201:400);if(!oidc)assert.equal(body.error,'invalid_client_metadata');
  }
  check('Client registration scope validation follows the canonical profile',true);
  const rawRegistration=async raw=>{const response=await fetch(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:raw});return {response,body:await response.json()};};
  const escapedWire=String.raw`{"redirect\u005furis":["https:\/\/escape.example\/callb\u0061ck?x=%2F"],"token_endpoint_auth_meth\u006fd":"n\u006fne","client_\u006eame":"Caf\u00e9 \ud83d\ude80"}`;
  assert.ok(escapedWire.includes('\\u005f'),'The actual HTTP body must retain lexical JSON escaping');
  const decodedRegistration=await rawRegistration(escapedWire);
  check('Raw JSON escaped metadata keys and values register their decoded semantic strings',decodedRegistration.response.status===201&&JSON.stringify(decodedRegistration.body.redirect_uris)==='["https://escape.example/callback?x=%2F"]'&&decodedRegistration.body.token_endpoint_auth_method==='none'&&decodedRegistration.body.client_name==='Café 🚀'&&typeof decodedRegistration.body.client_id==='string'&&!Object.hasOwn(decodedRegistration.body,'client_secret'));
  const clientCount=()=>app.adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace='clients'").get().n;
  const beforeLiteral=clientCount();
  for(const [raw,error] of [
   [String.raw`{"redirect\\u005furis":["https://escape.example/callback"],"token_endpoint_auth_method":"none"}`,'invalid_redirect_uri'],
   [String.raw`{"redirect_uris":["https://escape.example/callback"],"token_endpoint_auth_method":"n\\u006fne"}`,'invalid_client_metadata'],
  ]){const rejected=await rawRegistration(raw);assert.equal(rejected.response.status,400);assert.equal(rejected.body.error,error);assert.equal(rejected.body.client_id,undefined);assert.equal(rejected.body.client_secret,undefined);}
  check('Double escaped metadata names and enum values are not decoded a second time',clientCount()===beforeLiteral);
  const duplicateMembers=[String.raw`"redirect_uris":["https://escape.example/callback"]`,String.raw`"redirect\u005furis":["https://attacker.example/callback"]`];
  const beforeDuplicates=clientCount();
  for(const members of [duplicateMembers,[...duplicateMembers].reverse()]){
   const rejected=await rawRegistration('{'+members.join(',')+',"token_endpoint_auth_method":"none"}');
   assert.equal(rejected.response.status,400);assert.deepEqual(rejected.body,{error:'invalid_request'});
  }
  check('Differently escaped duplicate metadata keys are rejected in either order before client creation',clientCount()===beforeDuplicates);
  const wrongCaseRedirect=await rawRegistration('{"Redirect_uris":["https://case.example/callback"],"token_endpoint_auth_method":"none"}');
  check('Case-mismatched required metadata names cannot satisfy redirect registration',wrongCaseRedirect.response.status===400&&wrongCaseRedirect.body.error==='invalid_redirect_uri'&&wrongCaseRedirect.body.client_id===undefined);
  const wrongCaseAuthKey=await rawRegistration('{"redirect_uris":["https://case.example/callback"],"TOKEN_ENDPOINT_AUTH_METHOD":"none"}');
  assert.equal(wrongCaseAuthKey.response.status,201);assert.equal(wrongCaseAuthKey.body.token_endpoint_auth_method,'client_secret_basic');assert.equal(typeof wrongCaseAuthKey.body.client_secret,'string');assert.ok(wrongCaseAuthKey.body.client_secret.length>0);assert.equal(Object.hasOwn(wrongCaseAuthKey.body,'TOKEN_ENDPOINT_AUTH_METHOD'),false);
  const wrongCaseAuthValue=await rawRegistration('{"redirect_uris":["https://case.example/callback"],"token_endpoint_auth_method":"NONE"}');
  check('Case differences in authentication keys and enums cannot select public authentication',wrongCaseAuthValue.response.status===400&&wrongCaseAuthValue.body.error==='invalid_client_metadata'&&wrongCaseAuthValue.body.client_id===undefined);
  const distinctCaseKeys=await rawRegistration('{"redirect_uris":["https://case.example/callback"],"Redirect_uris":["https://attacker.example/callback"],"token_endpoint_auth_method":"none"}');
  assert.equal(distinctCaseKeys.response.status,201);
  const distinctStored=app.adapters.db.prepare("SELECT value FROM records WHERE namespace='clients' AND key=?").get(distinctCaseKeys.body.client_id);
  check('Differently cased metadata keys remain distinct and cannot override the registered redirect',JSON.stringify(distinctCaseKeys.body.redirect_uris)==='["https://case.example/callback"]'&&distinctCaseKeys.body.token_endpoint_auth_method==='none'&&!Object.hasOwn(distinctCaseKeys.body,'Redirect_uris')&&JSON.stringify(JSON.parse(distinctStored.value).redirect_uris)==='["https://case.example/callback"]');
  for(const method of ['none','client_secret_basic','client_secret_post']){
   const label=method==='none'?'Public':method==='client_secret_basic'?'Basic':'POST';
   const registration=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json',Origin:foreign},body:JSON.stringify({client_name:label+' profile boundary client',redirect_uris:['https://profile-client.example/callback'],token_endpoint_auth_method:method,grant_types:['authorization_code','refresh_token']})});
   assert.equal(registration.status,201);const client=await registration.json();
   check(label+' OAuth registration preserves profile scopes and authentication',client.token_endpoint_auth_method===method&&client.scope===scope&&(method==='none'?!Object.hasOwn(client,'client_secret'):typeof client.client_secret==='string'));
   const verifier=random(),state=random(),nonce=random();
   const params=new URLSearchParams({client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope,code_challenge:hash(verifier),code_challenge_method:'S256',state,...(oidc?{nonce,prompt:'consent'}:{})});
   let consentResponse=await browse(metadata.authorization_endpoint+'?'+params);
   for(let count=0;isAuthorizationNavigation(consentResponse)&&count<3;count++){
    const target=consentResponse.headers.get('location');assert.ok(target?.startsWith(app.origin+'/'),'Authorization must obtain consent before redirecting to the client');
    const location=new URL(target);if(location.pathname==='/__mock/google')upstreamScope=location.searchParams.get('scope');
    consentResponse=await browse(target);
   }
   const html=await consentResponse.text(),flow=html.match(/name="flow" value="([^"]+)"/),csrf=html.match(/name="csrf" value="([^"]+)"/);
   check(label+' OAuth authorization displays the exact granted scope consent',consentResponse.status===200&&!!flow&&!!csrf&&html.includes('Access: '+scope));
   const approved=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow:flow[1],csrf:csrf[1],approve:'yes'})});
   assert.equal(approved.status,302);const callback=new URL(approved.headers.get('location'));assert.equal(callback.origin,'https://profile-client.example');assert.equal(callback.searchParams.get('state'),state);assert.equal(callback.searchParams.get('iss'),metadata.issuer);assert.ok(callback.searchParams.get('code'));
   const authenticate=form=>{const fields={client_id:client.client_id,...form},headers={'Content-Type':'application/x-www-form-urlencoded',Origin:foreign};if(method==='client_secret_basic')headers.Authorization='Basic '+Buffer.from(encodeURIComponent(client.client_id)+':'+encodeURIComponent(client.client_secret)).toString('base64');else if(method==='client_secret_post')fields.client_secret=client.client_secret;return {method:'POST',headers,body:new URLSearchParams(fields)}};
   const tokenResponse=await fetch(metadata.token_endpoint,authenticate({grant_type:'authorization_code',code:callback.searchParams.get('code'),redirect_uri:client.redirect_uris[0],code_verifier:verifier}));const tokens=await tokenResponse.json(),access=await app.adapters.verifyJWT('corpo',tokens.access_token);
   const scopeMatches=value=>typeof value==='string'&&JSON.stringify(value.split(' ').sort())===JSON.stringify(scope.split(' ').sort());
   check(label+' OAuth authenticated code exchange grants exactly profile scopes',tokenResponse.status===200&&scopeMatches(tokens.scope)&&access.valid&&access.header.typ==='at+jwt'&&scopeMatches(access.claims.scope)&&access.claims.iss===metadata.issuer&&access.claims.client_id===client.client_id&&access.claims.aud===app.origin+'/mcp');
   if(oidc){const identity=await app.adapters.verifyJWT('corpo',tokens.id_token);assert.ok(identity.valid&&identity.claims.iss===metadata.issuer&&identity.claims.aud===client.client_id&&identity.claims.nonce===nonce&&identity.claims.sub===access.claims.sub)}else assert.ok(!Object.hasOwn(tokens,'id_token')&&!access.claims.scope.split(' ').includes('openid'));
   check(label+' Downstream ID token issuance follows the canonical OIDC capability',true);
   const refreshed=await fetch(metadata.token_endpoint,authenticate({grant_type:'refresh_token',refresh_token:tokens.refresh_token}));const fresh=await refreshed.json(),freshAccess=await app.adapters.verifyJWT('corpo',fresh.access_token);
   check(label+' OAuth refresh authenticates and retains exact profile scopes',refreshed.status===200&&typeof fresh.refresh_token==='string'&&fresh.refresh_token!==tokens.refresh_token&&scopeMatches(fresh.scope)&&freshAccess.valid&&scopeMatches(freshAccess.claims.scope)&&freshAccess.claims.client_id===client.client_id&&freshAccess.claims.sub===access.claims.sub);
   for(const jwt of [tokens.access_token,fresh.access_token]){
    assert.ok(verifyAdvertisedAccessToken(jwt,keys,metadata.issuer),'An actual endpoint-issued access token must verify using only the advertised public JWKS');
    const parts=jwt.split('.');parts[1]=Buffer.from(JSON.stringify({...JSON.parse(Buffer.from(parts[1],'base64url')),sub:'tampered-discovery-subject'})).toString('base64url');
    assert.equal(verifyAdvertisedAccessToken(parts.join('.'),keys,metadata.issuer),false,'Published key verification must reject payload tampering');
   }
   check(label+' code and refresh access tokens verify with the advertised issuer and public signing keys',true);
   const resource=await fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+fresh.access_token},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami',arguments:{}}})});const resourceBody=await resource.json();
   check(label+' OAuth access tokens open the protected MCP resource',resource.status===200&&resourceBody.result?.content?.[0]?.text===access.claims.sub);
   const userinfo=await fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer '+fresh.access_token}});
   if(oidc){assert.equal(userinfo.status,200);assert.equal((await userinfo.json()).sub,access.claims.sub)}else assert.equal(userinfo.status,404);
   check(label+' UserInfo availability follows the canonical OIDC capability',true);
   cacheResponses.push(tokenResponse,refreshed,resource,userinfo);
   for(const mode of metadata.response_modes_supported){
    const modeRequest=new URLSearchParams(params);modeRequest.set('scope','mcp:read');modeRequest.set('response_mode',mode);modeRequest.delete('nonce');modeRequest.delete('prompt');
    const modeResponse=await browse(metadata.authorization_endpoint+'?'+modeRequest);
    if(mode==='form_post'){assert.equal(modeResponse.status,200);const page=await modeResponse.text();assert.ok(page.includes('action="https://profile-client.example/callback"')&&page.includes('name="code"'))}
    else{assert.equal(modeResponse.status,302);const target=new URL(modeResponse.headers.get('location'));assert.ok((mode==='fragment'?new URLSearchParams(target.hash.slice(1)):target.searchParams).has('code'))}
   }
   check(label+' RFC8414 advertised response modes execute successfully',true);
   for(const extra of ['openid','offline_access']){
    const request=new URLSearchParams(params);request.set('scope','mcp:read '+extra);request.delete('prompt');
    let reply=await browse(metadata.authorization_endpoint+'?'+request);
    if(oidc&&reply.status===200){const page=await reply.text(),flow=page.match(/name="flow" value="([^"]+)"/),csrf=page.match(/name="csrf" value="([^"]+)"/);assert.ok(flow&&csrf);reply=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow:flow[1],csrf:csrf[1],approve:'yes'})})}
    assert.ok(await isNavigation(reply));assert.equal((await navigationTarget(reply)).searchParams.get('error'),oidc?null:'invalid_scope');
   }
   check(label+' Authorization scope boundary follows the canonical profile',true);
  }
  const malformed=await fetch(metadata.token_endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'client_id=a&client_id=b'});assert.equal(malformed.status,400);cacheResponses.push(malformed);
  check('Both profile HTTP sensitive paths forbid caching',cacheResponses.length>10&&cacheResponses.every(noCache));
  check('Upstream Google OpenID login remains separate from downstream scopes',typeof upstreamScope==='string'&&upstreamScope.split(' ').includes('openid')&&(!oidc?metadata.scopes_supported.every(s=>s!=='openid'&&s!=='offline_access'):true));
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared shared metadata assertion '+name);
  results.push({engine:actorRuntime==='tinyactors'?'tinyactors-embedded':'xstate',profile:authorizationProfile,suite:'shared',checks});
  console.log(actorRuntime+' / '+authorizationProfile+': '+checks.length+' shared OAuth/profile-boundary checks passed');
 }finally{await app.close()}
}
const saved={GOOGLE_CLIENT_ID:process.env.GOOGLE_CLIENT_ID,GOOGLE_CLIENT_SECRET:process.env.GOOGLE_CLIENT_SECRET};
try{
 process.env.GOOGLE_CLIENT_ID='metadata-fixture.apps.googleusercontent.com';process.env.GOOGLE_CLIENT_SECRET='metadata-test-only';
 for(const actorRuntime of ['tinyactors','xstate'])for(const authorizationProfile of ['oauth21','oidc-dynamic']){
  for(const origin of ['https://issuer.example','HTTPS://ISSUER.EXAMPLE:443','https://bücher.example','https://issuer.example:8443']){
   const expected=new URL(origin).origin,app=await startServer({port:0,origin,liveGoogle:true,actorRuntime,authorizationProfile});
   try{
    const response=await fetch('http://127.0.0.1:'+app.server.address().port+(authorizationProfile==='oidc-dynamic'?'/.well-known/openid-configuration':'/.well-known/oauth-authorization-server'),{headers:{Origin:foreign}});const m=await response.json();
    assert.equal(response.status,200);assert.equal(app.origin,expected);assert.equal(m.issuer,expected);
    const endpoints={authorization_endpoint:'authorize',token_endpoint:'token',registration_endpoint:'register',jwks_uri:'jwks',revocation_endpoint:'revoke',introspection_endpoint:'introspect',...(authorizationProfile==='oidc-dynamic'?{userinfo_endpoint:'userinfo'}:{})};
    for(const [name,path]of Object.entries(endpoints)){assert.equal(m[name],expected+'/'+path);assert.equal(new URL(m[name]).protocol,'https:');assert.equal(new URL(m[name]).origin,expected)}
    // Seed an already authorized grant so this issuer regression never contacts Google.
    const local='http://127.0.0.1:'+app.server.address().port;
    const registration=await fetch(local+'/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://canonical-client.example/callback'],token_endpoint_auth_method:'none'})});assert.equal(registration.status,201);const client=await registration.json();
    const code=random(),verifier=random(),nonce=random(),now=Math.floor(Date.now()/1000),scope=authorizationProfile==='oidc-dynamic'?'openid mcp:read':'mcp:read';
    const grant={client_id:client.client_id,redirect_uri:client.redirect_uris[0],resource:expected+'/mcp',scope,...(authorizationProfile==='oidc-dynamic'?{nonce}:{}),challenge:hash(verifier),challenge_method:'S256',subject:'canonical-fixture-subject',auth_time:now,expires:now+120,consumed:false,refresh:false};
    app.adapters.db.prepare('INSERT INTO records(namespace,key,version,value) VALUES(?,?,1,?)').run('codes',hash(code),JSON.stringify(grant));
    const token=await fetch(local+'/token',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({grant_type:'authorization_code',client_id:client.client_id,code,code_verifier:verifier,redirect_uri:client.redirect_uris[0]})});assert.equal(token.status,200);const tokens=await token.json(),access=await app.adapters.verifyJWT('corpo',tokens.access_token);assert.ok(access.valid);assert.equal(access.claims.iss,m.issuer);assert.equal(access.claims.aud,expected+'/mcp');
    if(authorizationProfile==='oidc-dynamic'){const identity=await app.adapters.verifyJWT('corpo',tokens.id_token);assert.ok(identity.valid);assert.equal(identity.claims.iss,m.issuer);assert.equal(identity.claims.aud,client.client_id);assert.equal(identity.claims.nonce,nonce)}else assert.ok(!Object.hasOwn(tokens,'id_token'));

   }finally{await app.close()}
  }
  for(const result of results.filter(r=>r.profile===authorizationProfile&&r.engine===(actorRuntime==='tinyactors'?'tinyactors-embedded':'xstate'))){
   result.checks.push('Production issuer metadata derives HTTPS endpoints');
   result.checks.push('Issuer configuration canonicalizes hostname IDNA and default ports once');
   result.checks.push('Issued token issuers match canonical metadata for configured origins');
  }
 }
 for(const origin of ['http://issuer.example','https://issuer.example/','https://issuer.example/path','https://issuer.example?query','https://issuer.example#fragment','https://user:pass@issuer.example'])await assert.rejects(startServer({port:0,origin,liveGoogle:true}));
 for(const r of results)r.checks.push('Malformed public issuers are rejected before startup');
 console.log('Production issuer contract: HTTPS endpoint derivation and invalid issuer rejection passed');
}finally{for(const [name,value]of Object.entries(saved))if(value===undefined)delete process.env[name];else process.env[name]=value}
for(const result of results)for(const c of selectedCases(result))for(const name of c.checks)assert.ok(result.checks.includes(name),'Missing metadata assertion '+name);
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/metadata-compliance.xml','<t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(result=>selectedCases(result).map(c=>'<t:result scenario="'+c.id+'" engine="'+result.engine+'" profile="'+result.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
