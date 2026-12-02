// Optional token-side features (the tokens stream): DPoP-bound refresh tokens,
// self-contained refresh tokens, the PKCE alternatives for legacy and OpenID
// clients, RFC 9068's optional claims, the optional members and views of
// introspection, a protected resource's cache of token state, revocation of
// every grant on a security event, and the fragment guard on redirects. Each is
// on in the complete profile and off in a strict one. Deterministic processors,
// embedded TinyActors.
import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {createPrivateKey,createPublicKey,sign as rsaSign} from 'node:crypto';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash,b64,NOW} from './testing/deterministic-adapters.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {providerMetadata} from './gateway.mjs';
import {encrypt as jweEncrypt} from './protocol/jose-encryption.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/tokens-features.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];

// Two client instance keys for DPoP (public test fixtures).
const dpopKey=pem=>{const privateKey=createPrivateKey(pem),jwk=createPublicKey(privateKey).export({format:'jwk'});return{privateKey,jwk:{kty:'RSA',n:jwk.n,e:jwk.e}}};
const instance=dpopKey(unsafeFixtureKeys.google),otherInstance=dpopKey(unsafeFixtureKeys.rotation);
const thumbprint=key=>hash('{"e":'+JSON.stringify(key.jwk.e)+',"kty":"RSA","n":'+JSON.stringify(key.jwk.n)+'}');
const decode=jwt=>{const [h,c]=jwt.split('.');return{header:JSON.parse(Buffer.from(h,'base64url')),claims:JSON.parse(Buffer.from(c,'base64url'))}};

for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'tokens-features',authTimeAvailable:true}),h=new Type(a),d=new Scenario(h,a),checks=[];
 const check=(name,condition,detail='')=>{assert.ok(condition,engine+': '+name+' '+detail);if(!checks.includes(name))checks.push(name)};
 const complete=config(undefined,undefined,'complete'),strict=config(undefined,undefined,'oauth21'),strictOIDC=config(undefined,undefined,'oidc-dynamic');
 const start=async(cfg,chart,request)=>{d.cfg=cfg;return(await d.start(chart,request)).response};
 const read=async(namespace,key)=>(await a.perform('urn:corpo:store','get',{namespace,key},'fixture-inspect'))[1];
 const put=(namespace,key,value)=>a.perform('urn:corpo:store','put',{namespace,key,value},'fixture-setup');
 const register=async(cfg,metadata)=>{const r=await start(cfg,'register',metadata);assert.equal(r.status,201,JSON.stringify(r.body));return r.body};
 const auth=c=>({client_id:c.client_id,...(c.client_secret?{authMethod:'client_secret_basic',client_secret:c.client_secret}:{})});
 const proof=(key,patch={},header={})=>{const message=b64(JSON.stringify({typ:'dpop+jwt',alg:'RS256',jwk:key.jwk,...header}))+'.'+b64(JSON.stringify({htm:'POST',htu:complete.issuer+'/token',iat:a.now(),jti:a.random(),...patch}));return message+'.'+rsaSign('RSA-SHA256',Buffer.from(message),key.privateKey).toString('base64url')};
 let serial=0;
 // The authorization endpoint through the upstream login and consent; returns the code or the error.
 async function authorize(cfg,client,patch={}){
  const n=++serial,oidc=cfg.features.oidc;
  const request={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:oidc?'openid mcp:read':'mcp:read',prompt:'consent',max_age:'600',state:'state-'+n,...(oidc?{nonce:'nonce-'+n}:{}),browserBinding:'browser-'+n,flow:'flow-'+n,...patch};
  for(const k of Object.keys(request))if(request[k]===undefined)delete request[k];
  d.cfg=cfg;const first=await d.start('authorize',request);const google=authorizationURL(first.response);
  if(google.origin!=='https://accounts.google.com')return{error:(google.hash&&google.hash!=='#_'?new URLSearchParams(google.hash.slice(1)):google.searchParams).get('error'),location:google};
  const code=a.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google});
  let r=await d.input(first.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:request.browserBinding});
  // An erroneous request's error comes back after the sign-in (docs/PLAN.md decision 12).
  if(r.status===302&&r.headers.Location?.startsWith(request.redirect_uri)){const failed=authorizationURL(r);return{error:(failed.hash&&failed.hash!=='#_'?new URLSearchParams(failed.hash.slice(1)):failed.searchParams).get('error'),location:failed,afterSignIn:true};}
  assert.equal(r.body?.view,'consent',JSON.stringify(r));
  r=await d.input(first.actor,'consent.submit',{csrf:r.body.csrf,approve:true,browserBinding:request.browserBinding});
  const location=authorizationURL(r);return{code:location.searchParams.get('code'),location,request};
 }
 const token=(cfg,client,form)=>start(cfg,'token',{...auth(client),...form});
 const redeem=(cfg,client,grant,verifier,extra={})=>token(cfg,client,{grant_type:'authorization_code',code:grant.code,redirect_uri:client.redirect_uris[0],...(verifier===undefined?{}:{code_verifier:verifier}),...extra});
 const refresh=(cfg,client,refreshToken,extra={})=>token(cfg,client,{grant_type:'refresh_token',refresh_token:refreshToken,...extra});
 const webClient=cfg=>register(cfg,{client_name:'Ledger',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code','refresh_token'],scope:cfg.features.oidc?'openid mcp:read':'mcp:read'});
 const codeAndTokens=async(cfg,client,extra={},patch={})=>{const verifier=a.random()+a.random();const grant=await authorize(cfg,client,{code_challenge:hash(verifier),code_challenge_method:'S256',...patch});assert.ok(grant.code,JSON.stringify(grant));const issued=await redeem(cfg,client,grant,verifier,extra);assert.equal(issued.status,200,JSON.stringify(issued.body));return issued.body};
 try{
  // ---- DPoP-bound refresh tokens (RFC 9449 5; OAuth 2.1 4.3.1; RFC 9700 4.14.2) ----
  {
   const client=await webClient(complete);
   const tokens=await codeAndTokens(complete,client,{dpop:proof(instance)});
   const record=(await read('refresh',hash(tokens.refresh_token))).value;
   check('A refresh token issued with a DPoP proof is bound to the proof key\'s thumbprint, and the access token stays a Bearer token',record.cnf?.jkt===thumbprint(instance)&&tokens.token_type==='Bearer');
   check('The metadata of a profile that binds refresh tokens advertises the DPoP signing algorithms',JSON.stringify(providerMetadata(complete).dpop_signing_alg_values_supported)==='["RS256"]'&&providerMetadata(strict).dpop_signing_alg_values_supported===undefined);
   const unproven=await refresh(complete,client,tokens.refresh_token);
   const foreign=await refresh(complete,client,tokens.refresh_token,{dpop:proof(otherInstance)});
   check('A bound refresh token without a proof, or with a proof by another key, is refused as invalid_grant',unproven.status===400&&unproven.body.error==='invalid_grant'&&foreign.status===400&&foreign.body.error==='invalid_grant');
   const replayedProof=proof(instance);
   const rotated=await refresh(complete,client,tokens.refresh_token,{dpop:replayedProof});
   check('A proof by the bound key refreshes it, and the rotated refresh token stays bound to the same key',rotated.status===200&&(await read('refresh',hash(rotated.body.refresh_token))).value.cnf?.jkt===thumbprint(instance),JSON.stringify(rotated.body));
   const replay=await refresh(complete,client,rotated.body.refresh_token,{dpop:replayedProof});
   const wrongURI=await refresh(complete,client,rotated.body.refresh_token,{dpop:proof(instance,{htu:complete.issuer+'/authorize'})});
   const wrongMethod=await refresh(complete,client,rotated.body.refresh_token,{dpop:proof(instance,{htm:'GET'})});
   const stale=await refresh(complete,client,rotated.body.refresh_token,{dpop:proof(instance,{iat:a.now()-600})});
   const forged=proof(instance).split('.');forged[2]=proof(otherInstance).split('.')[2];
   const badSignature=await refresh(complete,client,rotated.body.refresh_token,{dpop:forged.join('.')});
   const wrongType=await refresh(complete,client,rotated.body.refresh_token,{dpop:proof(instance,{},{typ:'JWT'})});
   check('A replayed proof, a proof for another URI or method, a stale proof, a proof whose signature fails and a proof of the wrong type are invalid_dpop_proof',[replay,wrongURI,wrongMethod,stale,badSignature,wrongType].every(r=>r.status===400&&r.body.error==='invalid_dpop_proof'),JSON.stringify([replay,wrongURI,wrongMethod,stale,badSignature,wrongType].map(r=>r.body)));
   const stillValid=await refresh(complete,client,rotated.body.refresh_token,{dpop:proof(instance)});
   check('Refused proofs consume nothing: the bound token still refreshes with a fresh proof',stillValid.status===200);
   const strictClient=await webClient(strict);
   const strictTokens=await codeAndTokens(strict,strictClient,{dpop:proof(instance)});
   const strictRecord=(await read('refresh',hash(strictTokens.refresh_token))).value;
   const strictRefresh=await refresh(strict,strictClient,strictTokens.refresh_token);
   check('A strict profile ignores the DPoP header: its refresh tokens are not bound and refresh without a proof',strictRecord.cnf===undefined&&strictRefresh.status===200);
  }
  // ---- Self-contained refresh tokens (OAuth 2.1 4.3.2 implementation note) ----
  {
   // An offline grant, so it outlives the browser session the key rotation waits beyond.
   const client=await register(complete,{client_name:'Ledger sync',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code','refresh_token'],scope:'openid mcp:read offline_access'}),other=await webClient(complete);
   const tokens=await codeAndTokens(complete,client,{},{scope:'openid mcp:read offline_access'});
   const encoded=decode(tokens.refresh_token),signature=await a.verifyJWT('corpo',tokens.refresh_token);
   const stored=(await read('refresh',hash(tokens.refresh_token))).value;
   check('A self-contained refresh token encodes its grant and client, typed rt+jwt and signed by the issuer',signature.valid&&encoded.header.typ==='rt+jwt'&&encoded.claims.grant===stored.family&&encoded.claims.client_id===client.client_id&&encoded.claims.iss===complete.issuer&&encoded.claims.exp===stored.expires);
   const parts=tokens.refresh_token.split('.');
   const tampered=[parts[0],b64(JSON.stringify({...encoded.claims,grant:'another-grant'})),parts[2]].join('.');
   const before=a.effects.length;
   const tamperedResponse=await refresh(complete,client,tampered);
   check('A refresh token whose encoded grant was changed fails its signature check and is refused before any lookup',tamperedResponse.status===400&&tamperedResponse.body.error==='invalid_grant'&&!a.effects.slice(before).some(e=>e.type==='urn:corpo:store'&&['refresh','families'].includes(e.data.namespace)),JSON.stringify(a.effects.slice(before).map(e=>e.event)));
   const idTokenAsRefresh=await refresh(complete,client,tokens.id_token),accessAsRefresh=await refresh(complete,client,tokens.access_token),otherClient=await refresh(complete,other,tokens.refresh_token);
   check('Another token of the issuer (an ID token, an access token) cannot stand in for a refresh token, nor can another client use it',[idTokenAsRefresh,accessAsRefresh,otherClient].every(r=>r.status===400&&r.body.error==='invalid_grant'));
   const rotated=await refresh(complete,client,tokens.refresh_token);
   check('The legitimate token still refreshes after the forgeries, and its successor is self-contained for the same grant',rotated.status===200&&decode(rotated.body.refresh_token).claims.grant===encoded.claims.grant&&decode(rotated.body.refresh_token).header.typ==='rt+jwt');
   // The signing key rotates daily; a retired key keeps verifying what it signed for as long as a refresh token lives.
   const maintenance=async cfg=>{d.cfg=cfg;await h.spawn('maintenance-cycle',{cfg});await(h.settle?h.settle():h.idle())};
   a.advance(86400+1);await maintenance(complete);a.advance(3600);await maintenance(complete);
   const afterRotation=await refresh(complete,client,rotated.body.refresh_token);
   check('After the signing key rotates and an hour passes, a self-contained refresh token signed by the retired key still refreshes',afterRotation.status===200&&a.signingKeys.current!==decode(rotated.body.refresh_token).header.kid,JSON.stringify(afterRotation.body));
   a.time=NOW;
   const strictClient=await webClient(strict);const strictTokens=await codeAndTokens(strict,strictClient);
   check('A strict profile issues opaque random refresh tokens that encode nothing',strictTokens.refresh_token.split('.').length===1);
  }
  // ---- PKCE: the nonce alternative of confidential OpenID clients (OAuth 2.1 7.5.1; RFC 9700 2.1.1; RFC 7636 5) ----
  {
   const confidential=await webClient(complete);
   const publicClient=await register(complete,{redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],scope:'openid mcp:read'});
   const grant=await authorize(complete,confidential);
   const issued=grant.code&&await redeem(complete,confidential,grant,undefined);
   const identity=issued&&await a.verifyJWT('corpo',issued.body.id_token);
   check('A confidential OpenID client that sends a nonce and no challenge gets a code, redeems it without a verifier, and its ID token carries the nonce',issued?.status===200&&identity.claims.nonce===grant.request.nonce,JSON.stringify(grant.error||issued?.body));
   const downgrade=await authorize(complete,confidential);
   const withVerifier=await redeem(complete,confidential,downgrade,a.random()+a.random());
   check('A verifier sent for a code issued without a challenge is refused (PKCE downgrade)',withVerifier.status===400&&withVerifier.body.error==='invalid_grant');
   const publicOmits=await authorize(complete,publicClient),noNonce=await authorize(complete,confidential,{nonce:undefined}),noOpenID=await authorize(complete,confidential,{scope:'mcp:read',nonce:undefined});
   check('Without PKCE, a public client, a request without a nonce or one without openid is refused',[publicOmits,noNonce,noOpenID].every(r=>r.error==='invalid_request'),JSON.stringify([publicOmits,noNonce,noOpenID].map(r=>r.error)));
   const strictClient=await webClient(strictOIDC);
   const strictOmits=await authorize(strictOIDC,strictClient);
   check('A strict OpenID profile requires S256 PKCE of confidential OpenID clients too',strictOmits.error==='invalid_request');
  }
  // ---- PKCE plain for clients still migrating (OAuth 2.1 7.5.2) ----
  {
   const legacy=await webClient(complete),modern=await webClient(complete);
   const migrating={...complete,plainPkceClients:[legacy.client_id]};
   const verifier=a.random()+a.random();
   const grant=await authorize(migrating,legacy,{code_challenge:verifier,code_challenge_method:'plain'});
   const wrong=await redeem(migrating,legacy,grant,a.random()+a.random());
   const plainGrant=await authorize(migrating,legacy,{code_challenge:verifier,code_challenge_method:'plain'});
   const issued=await redeem(migrating,legacy,plainGrant,verifier);
   const family=issued.status===200?(await read('families',(await read('refresh',hash(issued.body.refresh_token))).value.family)).value:null;
   const s256=await codeAndTokens(migrating,modern);
   const s256Family=(await read('families',(await read('refresh',hash(s256.refresh_token))).value.family)).value;
   check('A listed legacy client redeems a plain challenge with the verifier itself, and a wrong verifier is refused',grant.code&&wrong.status===400&&wrong.body.error==='invalid_grant'&&issued.status===200,JSON.stringify(issued.body));
   check('Its refresh token gets an extended lifetime (90 days against 30) while plain is still supported',family&&family.expires-family.created_at===7776000&&s256Family.expires-s256Family.created_at===2592000&&decode(issued.body.refresh_token).claims.exp-family.created_at===7776000);
   check('The metadata lists plain beside S256 while the migration lasts',JSON.stringify(providerMetadata(complete).code_challenge_methods_supported)==='["S256","plain"]'&&JSON.stringify(providerMetadata(strict).code_challenge_methods_supported)==='["S256"]');
   const unlisted=await authorize(migrating,modern,{code_challenge:verifier,code_challenge_method:'plain'});
   const strictLegacy=await webClient(strict);
   const strictPlain=await authorize({...strict,plainPkceClients:[strictLegacy.client_id]},strictLegacy,{code_challenge:verifier,code_challenge_method:'plain'});
   check('A client not listed as migrating, or any client of a strict profile, cannot use plain',unlisted.error==='invalid_request'&&strictPlain.error==='invalid_request');
  }
  // ---- RFC 9068 2.2.1 and 2.2.3.1: authentication information and authorization attributes ----
  {
   const client=await webClient(complete);
   const tokens=await codeAndTokens(complete,client);
   const first=decode(tokens.access_token).claims;
   await put('account-attributes',first.sub,{userName:'alice@ledger.example',groups:[{value:'g-17',display:'Accountants','$ref':'https://ledger.example/scim/Groups/g-17'}],roles:[{value:'approver',primary:true}],entitlements:[{value:'ledger:close-month',display:'Close the month'}],password:'never-copied'});
   a.advance(120);
   const renewed=await refresh(complete,client,tokens.refresh_token);
   const second=decode(renewed.body.access_token).claims;
   check('Access tokens carry the authentication time and level of the authorization response, unchanged across refreshes',typeof first.auth_time==='number'&&first.acr==='0'&&second.auth_time===first.auth_time&&second.acr===first.acr&&second.iat>first.iat,JSON.stringify([first,second]));
   check('Access tokens carry the owner\'s groups, roles and entitlements as SCIM User attributes, and nothing else of the account record',JSON.stringify(second.groups)===JSON.stringify([{value:'g-17',display:'Accountants',type:undefined,'$ref':'https://ledger.example/scim/Groups/g-17'}].map(g=>JSON.parse(JSON.stringify(g))))&&JSON.stringify(second.roles)==='[{"value":"approver","primary":true}]'&&JSON.stringify(second.entitlements)==='[{"value":"ledger:close-month","display":"Close the month"}]'&&second.password===undefined&&second.userName===undefined);
   const service=await register(complete,{grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const machine=decode((await token(complete,service,{grant_type:'client_credentials'})).body.access_token).claims;
   check('A client credentials token, which no resource owner authorized, carries neither',machine.acr===undefined&&machine.auth_time===undefined&&machine.groups===undefined);
   a.time=NOW;
   const strictClient=await webClient(strict);
   const strictAccess=decode((await codeAndTokens(strict,strictClient)).access_token).claims;
   await put('account-attributes',strictAccess.sub,{groups:[{value:'g-17'}]});
   check('A strict profile issues neither the authentication claims nor the attributes',strictAccess.acr===undefined&&strictAccess.auth_time===undefined&&decode((await refresh(strict,strictClient,(await codeAndTokens(strict,strictClient)).refresh_token)).body.access_token).claims.groups===undefined);
  }
  // ---- Introspection: optional members, a service-specific member, context and per-resource views (RFC 7662 2.1, 2.2) ----
  {
   const client=await webClient(complete),rs=await register(complete,{client_name:'Ledger API',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'}),narrow=await register(complete,{client_name:'Audit API',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const tokens=await codeAndTokens(complete,client),access=decode(tokens.access_token).claims;
   await put('account-attributes',access.sub,{userName:'alice@ledger.example'});
   const cfg={...complete,introspectionClientIds:[rs.client_id,narrow.client_id],introspectionScopeViews:{[narrow.client_id]:'openid'}};
   const introspect=(caller,token,extra={},c=cfg)=>start(c,'introspect',{...auth(caller),token,...extra});
   const full=(await introspect(rs,tokens.access_token)).body;
   check('An active access token\'s introspection carries iat, jti and the human-readable username of its owner',full.active===true&&full.iat===access.iat&&full.jti===access.jti&&full.username==='alice@ledger.example'&&full.nbf===undefined,JSON.stringify(full));
   const family=(await read('families',access.sid)).value;
   check('It carries the service-specific member urn:corpo:introspection:grant_expires, a collision-resistant name kept to this service',full['urn:corpo:introspection:grant_expires']===family.expires);
   const notBefore=a.jwt('corpo',{...access,jti:'not-before',nbf:access.iat+0},'at+jwt');
   check('A token with a not-before time is introspected with its nbf',(await introspect(rs,notBefore)).body.nbf===access.iat);
   const refreshView=(await introspect(rs,tokens.refresh_token)).body;
   check('A refresh token\'s introspection carries its username but no access-token identifiers',refreshView.active===true&&refreshView.username==='alice@ledger.example'&&refreshView.jti===undefined&&refreshView.iat===undefined);
   const here=(await introspect(rs,tokens.access_token,{resource:complete.resource})).body,elsewhere=(await introspect(rs,tokens.access_token,{resource:'https://payroll.example/api'})).body;
   check('A caller that names the resource it protects learns the token is active only when the token was issued for that resource',here.active===true&&JSON.stringify(elsewhere)==='{"active":false}');
   const unknownParameter=(await introspect(rs,tokens.access_token,{client_ip:'198.51.100.7'})).body;
   check('An extra parameter the server does not define is ignored',unknownParameter.active===true);
   const narrowed=(await introspect(narrow,tokens.access_token)).body;
   check('A protected resource configured with a narrower view sees only the scopes relevant to it',narrowed.active===true&&narrowed.scope==='openid'&&full.scope==='openid mcp:read',JSON.stringify([narrowed.scope,full.scope]));
   const strictClient=await webClient(strict),strictRS=await register(strict,{redirect_uris:['https://ledger.example/rs'],token_endpoint_auth_method:'client_secret_basic'});
   const strictTokens=await codeAndTokens(strict,strictClient);
   await put('account-attributes',decode(strictTokens.access_token).claims.sub,{userName:'alice@ledger.example'});
   const strictCfg={...strict,introspectionClientIds:[strictRS.client_id],introspectionScopeViews:{[strictRS.client_id]:'openid'}};
   const strictView=(await introspect(strictRS,strictTokens.access_token,{resource:'https://payroll.example/api'},strictCfg)).body;
   check('A strict profile answers with the registered members only, ignores the context parameter and applies no view',strictView.active===true&&['iat','jti','nbf','username','urn:corpo:introspection:grant_expires'].every(k=>strictView[k]===undefined)&&strictView.scope==='mcp:read',JSON.stringify(strictView));
  }
  // ---- A protected resource's cache of token state (RFC 7662 2.2 and 4) ----
  {
   const client=await webClient(complete);
   const tokens=await codeAndTokens(complete,client),access=decode(tokens.access_token).claims;
   const cached={...complete,resourceCacheSeconds:60};
   const call=(cfg,bearer)=>start(cfg,'resource',{bearer,rpcId:1,method:'tools/call',params:{name:'whoami'}});
   const first=await call(cached,tokens.access_token);
   const entry=(await read('resource-cache',hash(tokens.access_token))).value;
   check('The resource keeps the token state it obtained for its cache period, never past the token\'s exp',first.status===200&&entry.expires===Math.min(access.exp,a.now()+60)&&entry.claims.sub===access.sub);
   const family=await read('families',access.sid);await put('families',access.sid,{...family.value,revoked:true});
   a.advance(30);
   const within=await call(cached,tokens.access_token);
   a.advance(31);
   const after=await call(cached,tokens.access_token);
   check('Within the cache period a cached answer is used (liveness traded for load); after it the token state is asked again and the revocation is seen',within.status===200&&after.status===401);
   a.time=NOW;
   const short=await codeAndTokens(complete,client),shortClaims=decode(short.access_token).claims;
   const long={...complete,resourceCacheSeconds:3600};
   assert.equal((await call(long,short.access_token)).status,200);
   const longEntry=(await read('resource-cache',hash(short.access_token))).value;
   a.time=shortClaims.exp;
   const expired=await call(long,short.access_token);
   check('A cached answer is never used past the exp of the token it describes',longEntry.expires===shortClaims.exp&&expired.status===401);
   a.time=NOW;
   const strictClient=await webClient(strict),strictTokens=await codeAndTokens(strict,strictClient);
   await call(strict,strictTokens.access_token);
   check('A strict profile\'s resource keeps no cache',(await read('resource-cache',hash(strictTokens.access_token))).found===false);
  }
  // ---- Revocation on a security event (OAuth 2.1 4.3.3, RFC 9700 4.14.2) ----
  {
   const event=async(cfg,req)=>{await h.spawn('security-event',{cfg,req});await(h.settle?h.settle():h.idle())};
   const client=await webClient(complete),offline=await register(complete,{redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code','refresh_token'],scope:'openid mcp:read offline_access'});
   const one=await codeAndTokens(complete,client),two=await codeAndTokens(complete,offline,{},{scope:'openid mcp:read offline_access'}),owner=decode(one.access_token).claims.sub;
   const bystander={subject:'someone-else',client_id:client.client_id,resource:complete.resource,scope:'mcp:read',revoked:false,created_at:NOW,expires:NOW+3600};await put('families','bystander',bystander);
   await event(complete,{subject:owner,event:'password-change'});
   const families=await Promise.all([one,two].map(async t=>(await read('families',decode(t.access_token).claims.sid)).value));
   const refreshed=await refresh(complete,offline,two.refresh_token),resource=await start(complete,'resource',{bearer:one.access_token,rpcId:1,method:'tools/call',params:{name:'whoami'}});
   check('A password change revokes every grant of its owner: their refresh tokens and access tokens stop working',families.every(f=>f.revoked===true&&f.revoked_by==='password-change')&&refreshed.status===400&&resource.status===401);
   check('Another owner\'s grants are untouched',(await read('families','bystander')).value.revoked===false);
   // A logout at the authorization server, through the owner's grant management page.
   const three=await codeAndTokens(complete,offline,{},{scope:'openid mcp:read offline_access'}),sid=decode(three.access_token).claims.sid;
   await put('sessions','owner-browser',{id:'owner-epoch',subject:owner,expires:a.now()+3600});
   const manage=async(cfg,operation,extra={})=>{d.cfg=cfg;return(await d.start('grant-management',{operation,browserBinding:'owner-browser',flow:'owner-flow-'+(++serial),...extra})).response};
   const listed=await manage(complete,'list');const out=await manage(complete,'logout',{csrf:listed.body.csrf});
   check('Signing out at the authorization server is a security event: the owner\'s offline grants are revoked too',out.status===303&&(await read('families',sid)).value.revoked===true&&(await refresh(complete,offline,three.refresh_token)).status===400);
   const strictClient=await register(strict,{redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code','refresh_token']});
   const strictTokens=await codeAndTokens(strict,strictClient),strictOwner=decode(strictTokens.access_token).claims;
   await event(strict,{subject:strictOwner.sub,event:'password-change'});
   await put('sessions','strict-browser',{id:'strict-epoch',subject:strictOwner.sub,expires:a.now()+3600});
   d.cfg=strict;const strictList=(await d.start('grant-management',{operation:'list',browserBinding:'strict-browser',flow:'strict-flow'})).response;
   const strictOut=(await d.start('grant-management',{operation:'logout',browserBinding:'strict-browser',flow:'strict-flow-2',csrf:strictList.body.csrf})).response;
   check('A strict profile revokes nothing automatically, neither on a security event nor on logout',strictOut.status===303&&(await read('families',strictOwner.sid)).value.revoked===false);
  }
  // ---- The fragment guard on redirects (RFC 9700 4.11.2) ----
  {
   const client=await webClient(complete),verifier=a.random()+a.random();
   const grant=await authorize(complete,client,{code_challenge:hash(verifier),code_challenge_method:'S256'});
   const strictClient=await webClient(strict),strictGrant=await authorize(strict,strictClient,{code_challenge:hash(verifier),code_challenge_method:'S256'});
   check('A query-mode authorization response ends with the empty fragment #_, so the browser cannot reattach the request\'s fragment',grant.location.hash==='#_'&&grant.location.searchParams.get('code')===grant.code&&(await redeem(complete,client,grant,verifier)).status===200);
   check('A strict profile\'s redirect carries no fragment',strictGrant.location.hash==='');
  }
  // ---- Encrypted access tokens (OAuth 2.1 7.4.3; RFC 9068 4) ----
  {
   const resourceKey=(({n,e})=>({kty:'RSA',n,e}))(createPublicKey(createPrivateKey(unsafeFixtureKeys.encryption)).export({format:'jwk'}));
   const negotiated={...complete,resourceEncryption:{alg:'RSA-OAEP-256',enc:'A256GCM',jwk:resourceKey,kid:'corpo-enc-1'}};
   const client=await webClient(negotiated);
   const tokens=await codeAndTokens(negotiated,client);
   const [header]=tokens.access_token.split('.'),jweHeader=JSON.parse(Buffer.from(header,'base64url'));
   const readable=tokens.access_token.split('.').slice(1).some(part=>{try{return /"sub"|"scope"/.test(Buffer.from(part,'base64url').toString('latin1'))}catch{return false}});
   check('When the resource server registered an encryption key, the access token the client receives is a JWE (a nested JWT) whose contents the client cannot read',tokens.access_token.split('.').length===5&&jweHeader.alg==='RSA-OAEP-256'&&jweHeader.enc==='A256GCM'&&jweHeader.cty==='JWT'&&!readable,JSON.stringify(jweHeader));
   // No cache period here: each call asks for the token state again.
   const call=(cfg,bearer)=>start({...cfg,resourceCacheSeconds:0},'resource',{bearer,rpcId:1,method:'tools/call',params:{name:'whoami'}});
   const opened=await call(negotiated,tokens.access_token);
   const rsClient=await register(negotiated,{grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const introspected=(await start({...negotiated,introspectionClientIds:[rsClient.client_id]},'introspect',{...auth(rsClient),token:tokens.access_token})).body;
   check('The resource decrypts it with its registered key and algorithms, verifies the signed token inside, and introspection reads it the same way',opened.status===200&&introspected.active===true&&introspected.client_id===client.client_id,JSON.stringify([opened.status,introspected]));
   const signedOnly=a.jwt('corpo',{iss:complete.issuer,aud:complete.resource,sub:'user_fixture',client_id:client.client_id,scope:'mcp:read',iat:a.now(),exp:a.now()+300,jti:'signed-only',sid:decode((await codeAndTokens(complete,await webClient(complete))).access_token).claims.sid},'at+jwt');
   {const refused=await call(negotiated,signedOnly),plain=await call(complete,signedOnly);check('Once encryption is negotiated, an access token that is only signed is refused',plain.status===200&&refused.status===401,JSON.stringify([plain,refused]));}
   const inner=(await a.perform('urn:corpo:crypto','decrypt',{keyRef:'corpo',jwe:tokens.access_token},'fixture-inspect'))[1].plaintext;
   const otherEnc=await jweEncrypt({alg:'RSA-OAEP-256',enc:'A128GCM',jwk:resourceKey,kid:'corpo-enc-1',cty:'JWT'},inner);
   check('A JWE with algorithms other than the registered ones, or one sent where no encryption was negotiated, is refused',(await call(negotiated,otherEnc)).status===401&&(await call(complete,tokens.access_token)).status===401);
   const revoked=await start(negotiated,'revoke',{...auth(client),token:tokens.access_token,token_type_hint:'access_token'});
   check('An encrypted access token can be revoked by its client',revoked.status===200&&(await call(negotiated,tokens.access_token)).status===401);
   const strictClient=await webClient(strict);
   const strictTokens=await codeAndTokens({...strict,resourceEncryption:negotiated.resourceEncryption},strictClient);
   check('A strict profile issues signed access tokens only, whatever the resource registered',strictTokens.access_token.split('.').length===3);
  }
  // ---- A claimed https redirect as a native app's identity (OAuth 2.1 7.3.3) ----
  {
   const again=async(cfg,client,browserBinding)=>{
    const verifier=a.random()+a.random(),first=await authorize(cfg,client,{code_challenge:hash(verifier),code_challenge_method:'S256',browserBinding});assert.ok(first.code,JSON.stringify(first));
    const n=++serial;d.cfg=cfg;
    return(await d.start('authorize',{client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:cfg.features.oidc?'openid mcp:read':'mcp:read',state:'again-'+n,...(cfg.features.oidc?{nonce:'nonce-'+n}:{}),code_challenge:hash(verifier),code_challenge_method:'S256',browserBinding,flow:'flow-again-'+n})).response;
   };
   const nativeApp=cfg=>register(cfg,{client_name:'Ledger for phones',application_type:'native',redirect_uris:['https://app.ledger.example/oauth/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],scope:cfg.features.oidc?'openid mcp:read':'mcp:read'});
   const reused=await again(complete,await nativeApp(complete),'phone-browser');
   check('A native app whose redirect is a claimed https URL is accepted as identified: its earlier consent is reused without asking again',reused.status===302&&new URL(reused.headers.Location).searchParams.get('code')&&new URL(reused.headers.Location).origin==='https://app.ledger.example',JSON.stringify(reused.body||reused.headers));
   const asked=await again(strict,await nativeApp(strict),'strict-phone-browser');
   check('A strict profile does not take a native app\'s https redirect as identity proof: the person is asked again',asked.status===200&&asked.body.view==='consent');
  }
  // ---- Another authentication method, mapped to the registration record (OAuth 2.1 2.4.4) ----
  {
   const clientKey=dpopKey(unsafeFixtureKeys.rotation),assertionType='urn:ietf:params:oauth:client-assertion-type:jwt-bearer';
   const assertion=(client,patch={})=>{const message=b64(JSON.stringify({alg:'RS256',typ:'client-authentication+jwt',kid:'nightly-key'}))+'.'+b64(JSON.stringify({iss:client.client_id,sub:client.client_id,aud:complete.issuer,exp:a.now()+300,jti:a.random(),...patch}));return message+'.'+rsaSign('RSA-SHA256',Buffer.from(message),clientKey.privateKey).toString('base64url')};
   const keyClient=await register(complete,{client_name:'Nightly export',grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_signing_alg:'RS256',jwks:{keys:[{...clientKey.jwk,kid:'nightly-key',use:'sig'}]},scope:'mcp:read'});
   const secretClient=await register(complete,{client_name:'Nightly import',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const viaAssertion=await start(complete,'token',{grant_type:'client_credentials',client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient)});
   const viaSecret=await start(complete,'token',{grant_type:'client_credentials',client_id:keyClient.client_id,authMethod:'client_secret_basic',client_secret:'guessed'});
   const assertionForSecretClient=await start(complete,'token',{grant_type:'client_credentials',client_id:secretClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(secretClient)});
   check('The registration record names each client\'s authentication method, and only that method authenticates it: a private_key_jwt client with its assertion (audience: the issuer identifier), never with a secret, and a secret client never with an assertion',viaAssertion.status===200&&viaSecret.status===401&&viaSecret.body.error==='invalid_client'&&assertionForSecretClient.status!==200&&assertionForSecretClient.body.error==='invalid_client',JSON.stringify([viaAssertion.body,viaSecret.body,assertionForSecretClient.body]));
   d.cfg=strict;const strictKeyClient=(await d.start('register',{grant_types:['authorization_code'],redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'private_key_jwt',jwks:{keys:[{...clientKey.jwk,kid:'nightly-key',use:'sig'}]}})).response;
   check('A strict profile offers no other method: a client cannot register for private_key_jwt',strictKeyClient.status===400&&strictKeyClient.body.error==='invalid_client_metadata',JSON.stringify(strictKeyClient.body));
  }
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' token feature checks passed');
 }finally{await h.close();a.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/tokens-features.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n');
