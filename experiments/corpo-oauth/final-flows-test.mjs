// The final flows on the provider's charts, on deterministic processors: the
// device authorization grant (RFC 8628), an extension grant with endpoints of its
// own (OAuth 2.1 1.3); stateless authorization codes that carry the grant and its
// PKCE challenge sealed so only the server can open them (RFC 7636 7.2); and the
// redirect URI trusted without a registered match when it came inside a Request
// Object signed with the client's registered key (RFC 9700 4.1.3). Each feature
// on in the complete profile and off in a strict one. scenarios/final-flows.xml.
import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {createPrivateKey,createPublicKey,sign} from 'node:crypto';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash,b64} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {authorizationURL,authorizationParams} from './testing/authorization-navigation.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {encrypt,rsaPrivateJWK,publicPart} from './protocol/jose-encryption.mjs';
import {providerMetadata} from './gateway.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/final-flows.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const DEVICE='urn:ietf:params:oauth:grant-type:device_code',VERIFIER='v'.repeat(43);
const requestKey={privateKey:createPrivateKey(unsafeFixtureKeys.corpo),publicKey:createPublicKey(unsafeFixtureKeys.corpo)};
const requestJWK={...requestKey.publicKey.export({format:'jwk'}),kid:'request-key',alg:'RS256',use:'sig'};
const signed=(claims,key=requestKey.privateKey,header={alg:'RS256',kid:'request-key'})=>{const input=b64(JSON.stringify(header))+'.'+b64(JSON.stringify(claims));return input+'.'+sign('RSA-SHA256',Buffer.from(input),key).toString('base64url')};
const unsecured=claims=>b64(JSON.stringify({alg:'none'}))+'.'+b64(JSON.stringify(claims))+'.';
const segments=jwe=>jwe.split('.').map(part=>{try{return Buffer.from(part,'base64url').toString('latin1')}catch{return ''}}).join('\n');

for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'final-flows/'+engine}),h=new Type(a),d=new Scenario(h,a),checks=[],random=createTestEntropy('final-flows-input/'+engine);
 const check=(name,condition,detail='')=>{assert.ok(condition,engine+': '+name+' '+detail);checks.push(name)};
 const complete=config(undefined,undefined,'complete'),strict=config(undefined,undefined,'oauth21'),dynamic=config(undefined,undefined,'oidc-dynamic');
 const start=async(chart,req,cfg=complete)=>{d.cfg=cfg;return d.start(chart,req)};
 const register=async(metadata,cfg=complete)=>(await start('register',metadata,cfg)).response;
 // The person signs in at the (fixture) upstream provider the provider sends them to.
 const signIn=async(begun,browserBinding)=>{
  const google=authorizationURL(begun.response);assert.equal(google.origin,'https://accounts.google.com',JSON.stringify(begun.response));
  const code=a.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google});
  return d.input(begun.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding});
 };
 const records=namespace=>[...a.records].filter(([key])=>JSON.parse(key)[0]===namespace).map(([key,record])=>({key:JSON.parse(key)[1],...record}));
 try{
  // ---------------- The device authorization grant (RFC 8628) ----------------
  const tvResponse=await register({client_name:'Living room TV',grant_types:[DEVICE,'refresh_token'],token_endpoint_auth_method:'none',scope:'mcp:read'});
  const tv=tvResponse.body;
  check('A public client without redirect URIs registers for the device grant',tvResponse.status===201&&tv.grant_types.includes(DEVICE)&&!tv.redirect_uris,JSON.stringify(tv));
  const metadata=providerMetadata(complete),strictMetadata=providerMetadata(strict);
  check('The complete profile advertises the device authorization endpoint and the device grant type',metadata.device_authorization_endpoint===complete.issuer+'/device_authorization'&&metadata.grant_types_supported.includes(DEVICE));
  const authorization=async(client,extra={},cfg=complete)=>(await start('device-authorization',{client_id:client.client_id,authMethod:null,...extra},cfg)).response;
  const poll=async(client,deviceCode,extra={},cfg=complete)=>(await start('token',{grant_type:DEVICE,device_code:deviceCode,client_id:client.client_id,authMethod:null,...extra},cfg)).response;
  const issued=await authorization(tv);
  const userCode=issued.body.user_code;
  check('The device authorization endpoint answers a device code, a user code, the verification URIs, the lifetime and the interval',issued.status===200&&typeof issued.body.device_code==='string'&&issued.body.device_code.length>=43&&/^[BCDFGHJKLMNPQRSTVWXZ]{4}-[BCDFGHJKLMNPQRSTVWXZ]{4}$/.test(userCode)&&issued.body.verification_uri===complete.issuer+'/device'&&issued.body.verification_uri_complete===complete.issuer+'/device?user_code='+userCode.replace('-','')&&issued.body.expires_in===600&&issued.body.interval===5&&issued.headers['Cache-Control']==='no-store',JSON.stringify(issued));
  check('The store keeps the device code by its hash only',records('device-codes').some(r=>r.key===hash(issued.body.device_code))&&!JSON.stringify([...a.records]).includes(issued.body.device_code));
  const pending=await poll(tv,issued.body.device_code);
  check('A poll before the person decides is authorization_pending',pending.status===400&&pending.body.error==='authorization_pending',JSON.stringify(pending));
  const hurried=await poll(tv,issued.body.device_code);
  const interval=records('device-codes').find(r=>r.key===hash(issued.body.device_code)).value.interval;
  check('A poll sooner than the interval is slow_down, and the interval grows by 5 seconds',hurried.status===400&&hurried.body.error==='slow_down'&&interval===10,JSON.stringify(hurried)+' '+interval);
  // The verification page: a person on another device enters the code.
  const page=await start('device-verification',{browserBinding:random(),flow:random()});
  check('The verification page without a code asks for one',page.response.status===200&&page.response.body.view==='device_code'&&!page.response.body.error);
  const unknown=await start('device-verification',{user_code:'BBBB-BBBB',browserBinding:random(),flow:random()});
  const garbage=await start('device-verification',{user_code:'<script>',browserBinding:random(),flow:random()});
  check('An unknown or malformed user code is refused on the page',unknown.response.status===400&&unknown.response.body.error==='invalid_user_code'&&garbage.response.status===400&&garbage.response.body.error==='invalid_user_code');
  const browser=random(),flow=random();
  const begun=await start('device-verification',{user_code:userCode.toLowerCase().replace('-',' - '),browserBinding:browser,flow});
  const consent=await signIn(begun,browser);
  check('The user code is compared without case or the dash, the person signs in, and the page names the client, the access and the code to compare',consent.status===200&&consent.body.view==='device_consent'&&consent.body.clientName==='Living room TV'&&consent.body.scope==='mcp:read'&&consent.body.userCode===userCode,JSON.stringify(consent));
  const forged=await d.input(begun.actor,'consent.submit',{csrf:'not-the-csrf',approve:true,browserBinding:browser});
  check('A decision without the page\'s CSRF value and browser binding is refused',forged.status===403);
  const approved=await d.input(begun.actor,'consent.submit',{csrf:consent.body.csrf,approve:true,browserBinding:browser});
  check('The person approves on the verification page',approved.status===200&&approved.body.view==='device_decided'&&approved.body.approved===true,JSON.stringify(approved));
  const reused=await start('device-verification',{user_code:userCode,browserBinding:browser,flow:random()});
  check('A user code that was decided cannot be used again',reused.response.status===400&&reused.response.body.error==='expired_user_code');
  await h.advance(10);
  const tokens=await poll(tv,issued.body.device_code);
  const claims=tokens.status===200?(await a.verifyJWT('corpo',tokens.body.access_token)).claims:{};
  check('After approval the next poll gets the access token for the person, and a refresh token',tokens.status===200&&tokens.body.token_type==='Bearer'&&tokens.body.scope==='mcp:read'&&typeof tokens.body.refresh_token==='string'&&claims.sub&&claims.client_id===tv.client_id&&claims.aud===complete.resource,JSON.stringify(tokens));
  d.cfg=complete;const resource=await d.resource(tokens.body.access_token);
  check('The device\'s access token opens the protected resource',resource.status===200);
  await h.advance(10);
  const again=await poll(tv,issued.body.device_code);
  check('A device code is used once',again.status===400&&again.body.error==='invalid_grant');
  const refreshed=(await start('token',{grant_type:'refresh_token',refresh_token:tokens.body.refresh_token,client_id:tv.client_id,authMethod:null})).response;
  check('The device\'s refresh token refreshes as any other',refreshed.status===200&&typeof refreshed.body.access_token==='string',JSON.stringify(refreshed));
  // Denied, expired, another client's, a client not registered for the grant.
  const second=await authorization(tv),browser2=random();
  const begun2=await start('device-verification',{user_code:second.body.user_code,browserBinding:browser2,flow:random()});
  const consent2=await signIn(begun2,browser2);
  await d.input(begun2.actor,'consent.submit',{csrf:consent2.body.csrf,approve:false,browserBinding:browser2});
  const denied=await poll(tv,second.body.device_code);
  check('A device code the person denied is access_denied',denied.status===400&&denied.body.error==='access_denied',JSON.stringify(denied));
  const other=await register({client_name:'Kitchen speaker',grant_types:[DEVICE],token_endpoint_auth_method:'none',scope:'mcp:read'});
  const third=await authorization(tv);
  const stolen=await poll(other.body,third.body.device_code);
  check('A device code polled by another client is invalid_grant',stolen.status===400&&stolen.body.error==='invalid_grant');
  await h.advance(601);
  const expired=await poll(tv,third.body.device_code);
  check('A device code past its lifetime is expired_token',expired.status===400&&expired.body.error==='expired_token');
  const web=await register({redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',scope:'mcp:read'});
  const notRegistered=await authorization(web.body);
  const notRegisteredPoll=await poll(web.body,issued.body.device_code);
  check('A client not registered for the device grant is unauthorized_client at both endpoints',notRegistered.status===400&&notRegistered.body.error==='unauthorized_client'&&notRegisteredPoll.status===400&&notRegisteredPoll.body.error==='unauthorized_client');
  const openid=await authorization(tv,{scope:'openid'});
  check('A device authorization request beyond the client\'s scope is invalid_scope',openid.status===400&&openid.body.error==='invalid_scope');
  // Off in the strict profile.
  const strictClient=await register({grant_types:[DEVICE],token_endpoint_auth_method:'none'},strict);
  const strictWeb=await register({redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'},strict);
  const strictEndpoint=await authorization(strictWeb.body,{},strict);
  const strictPage=await start('device-verification',{user_code:userCode,browserBinding:random(),flow:random()},strict);
  const strictPoll=await poll(strictWeb.body,issued.body.device_code,{},strict);
  check('A strict profile offers no device grant: no endpoint in its metadata, no registration for it, its endpoints answer 404 and the token endpoint unsupported_grant_type',!('device_authorization_endpoint' in strictMetadata)&&!strictMetadata.grant_types_supported.includes(DEVICE)&&strictClient.status===400&&strictEndpoint.status===404&&strictPage.response.status===404&&strictPoll.status===400&&strictPoll.body.error==='unsupported_grant_type',JSON.stringify([strictClient.status,strictEndpoint.status,strictPage.response.status,strictPoll.body]));

  // ---------------- Stateless authorization codes (RFC 7636 7.2) ----------------
  const app=(await register({client_name:'Notes',redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token'],scope:'mcp:read'})).body;
  const codeFlow=async(client,extra={},cfg=complete)=>{
   const browserBinding=random(),req={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'mcp:read',state:random(),code_challenge:hash(VERIFIER),code_challenge_method:'S256',prompt:'consent',flow:random(),browserBinding,...extra};
   const begun=await start('authorize',req,cfg),consent=await signIn(begun,browserBinding);assert.equal(consent.body?.view,'consent',JSON.stringify(consent));
   const response=await d.input(begun.actor,'consent.submit',{csrf:consent.body.csrf,approve:true,browserBinding});
   return authorizationParams(response).get('code');
  };
  const before=records('codes').length;
  const code=await codeFlow(app);
  const header=JSON.parse(Buffer.from(code.split('.')[0],'base64url').toString());
  check('A stateless code is a JWE sealed with the server\'s own key (dir, A256GCM), and no grant is stored for it',code.split('.').length===5&&header.alg==='dir'&&header.enc==='A256GCM'&&records('codes').length===before,JSON.stringify(header));
  const sealedToken=(await start('token',{grant_type:'authorization_code',code,code_verifier:VERIFIER,client_id:app.client_id,redirect_uri:app.redirect_uris[0],authMethod:null})).response;
  check('The stateless code redeems for tokens with its verifier',sealedToken.status===200&&typeof sealedToken.body.refresh_token==='string',JSON.stringify(sealedToken));
  const replay=(await start('token',{grant_type:'authorization_code',code,code_verifier:VERIFIER,client_id:app.client_id,redirect_uri:app.redirect_uris[0],authMethod:null})).response;
  const afterReplay=(await start('token',{grant_type:'refresh_token',refresh_token:sealedToken.body.refresh_token,client_id:app.client_id,authMethod:null})).response;
  check('A stateless code is still used once: its id is in the replay cache, a second use fails and revokes what the first issued',replay.status===400&&replay.body.error==='invalid_grant'&&records('code-ids').length>=1&&afterReplay.status===400,JSON.stringify([replay.body,afterReplay.body]));
  const parts=(await codeFlow(app)).split('.'),last=parts[3];parts[3]=(last[0]==='A'?'B':'A')+last.slice(1);
  const tampered=(await start('token',{grant_type:'authorization_code',code:parts.join('.'),code_verifier:VERIFIER,client_id:app.client_id,redirect_uri:app.redirect_uris[0],authMethod:null})).response;
  check('A stateless code changed in transit does not open: invalid_grant',tampered.status===400&&tampered.body.error==='invalid_grant');
  // A forger knows the format and the provider's published encryption key, but not the sealing key.
  const grant={jti:'forged',iss:complete.issuer,typ:'authorization_code',client_id:app.client_id,redirect_uri:app.redirect_uris[0],resource:complete.resource,scope:'mcp:read',challenge:hash(VERIFIER),challenge_method:'S256',subject:'victim',expires:a.now()+100,consumed:false,refresh:false};
  const providerPublic=publicPart(await rsaPrivateJWK(unsafeFixtureKeys.encryption));
  const toPublicKey=await encrypt({alg:'RSA-OAEP-256',enc:'A256GCM',jwk:providerPublic,kid:'corpo-enc-1'},JSON.stringify(grant));
  const guessedSecret=await encrypt({alg:'dir',enc:'A256GCM',secret:'x'.repeat(43),kid:'codes-1'},JSON.stringify(grant));
  const forgedResults=[];for(const forgedCode of [toPublicKey,guessedSecret])forgedResults.push((await start('token',{grant_type:'authorization_code',code:forgedCode,code_verifier:VERIFIER,client_id:app.client_id,redirect_uri:app.redirect_uris[0],authMethod:null})).response);
  check('A code made by anyone but the server, even encrypted to its published key, is refused',forgedResults.every(r=>r.status===400&&r.body.error==='invalid_grant'));
  // A client still migrating to S256 (pkce-plain-migration): its plain challenge rides in the code.
  const legacy=(await register({client_name:'Legacy',redirect_uris:['https://legacy.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],scope:'mcp:read'})).body;
  const plainCfg={...complete,plainPkceClients:[legacy.client_id]},plainChallenge='plain-'+'q'.repeat(40);
  const plainCode=await codeFlow(legacy,{code_challenge:plainChallenge,code_challenge_method:'plain'},plainCfg);
  check('A plain challenge carried inside a stateless code is encrypted: neither the code nor any of its decoded parts shows it',plainCode.split('.').length===5&&!plainCode.includes(plainChallenge)&&!segments(plainCode).includes(plainChallenge)&&!segments(plainCode).includes('plain'));
  const plainWrong=(await start('token',{grant_type:'authorization_code',code:plainCode,code_verifier:'plain-'+'r'.repeat(40),client_id:legacy.client_id,redirect_uri:legacy.redirect_uris[0],authMethod:null},plainCfg)).response;
  const plainRight=(await start('token',{grant_type:'authorization_code',code:plainCode,code_verifier:plainChallenge,client_id:legacy.client_id,redirect_uri:legacy.redirect_uris[0],authMethod:null},plainCfg)).response;
  check('Only the server extracts the plain challenge: a wrong verifier fails, the right one redeems',plainWrong.status===400&&plainWrong.body.error==='invalid_grant'&&plainRight.status===200,JSON.stringify([plainWrong.body,plainRight.body]));
  // Off in a strict profile: the code is a random value whose grant is stored.
  const strictApp=(await register({redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'},strict)).body;
  const storedBefore=records('codes').length,strictCode=await codeFlow(strictApp,{},strict);
  const strictSealed=(await start('token',{grant_type:'authorization_code',code:guessedSecret,code_verifier:VERIFIER,client_id:strictApp.client_id,authMethod:null},strict)).response;
  check('A strict profile issues stored codes: a random value, its grant stored by hash; a sealed code means nothing there',strictCode.split('.').length===1&&records('codes').length===storedBefore+1&&strictSealed.status===400&&strictSealed.body.error==='invalid_grant');

  // ---------------- Redirect URIs in signed Request Objects (RFC 9700 4.1.3) ----------------
  const rp=(await register({client_name:'Signed RP',redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',response_types:['code'],grant_types:['authorization_code'],scope:'openid mcp:read',jwks:{keys:[requestJWK]},request_object_signing_alg:'RS256'})).body;
  const elsewhere='https://rp.example/per-request/'+random().slice(0,8);
  const authorizeRequest=(client,object,extra={})=>({client_id:client.client_id,response_type:'code',scope:'openid mcp:read',state:random(),nonce:random(),code_challenge:hash(VERIFIER),code_challenge_method:'S256',prompt:'consent',flow:random(),browserBinding:random(),...(object?{request:object}:{}),...extra});
  const objectClaims=(client,extra={})=>({iss:client.client_id,aud:complete.issuer,client_id:client.client_id,response_type:'code',scope:'openid mcp:read',exp:a.now()+300,...extra});
  const trustedReq=authorizeRequest(rp,signed(objectClaims(rp,{redirect_uri:elsewhere})));
  const trusted=await start('authorize',trustedReq);
  const trustedConsent=trusted.response.status===302&&authorizationURL(trusted.response).origin==='https://accounts.google.com'?await signIn(trusted,trustedReq.browserBinding):trusted.response;
  const trustedResponse=trustedConsent.body?.view==='consent'?await d.input(trusted.actor,'consent.submit',{csrf:trustedConsent.body.csrf,approve:true,browserBinding:trustedReq.browserBinding}):trustedConsent;
  const trustedTarget=trustedResponse.status===302?authorizationURL(trustedResponse):null;
  check('A redirect URI inside a Request Object signed with the client\'s registered key is trusted without a registered match: the code goes there',trustedConsent.body?.redirectUri===elsewhere&&trustedTarget&&trustedTarget.origin+trustedTarget.pathname===elsewhere&&trustedTarget.searchParams.get('code'),JSON.stringify(trustedResponse).slice(0,400));
  const trustedTokens=(await start('token',{grant_type:'authorization_code',code:trustedTarget.searchParams.get('code'),code_verifier:VERIFIER,client_id:rp.client_id,redirect_uri:elsewhere,authMethod:null})).response;
  check('The code issued to the signed redirect URI redeems with that redirect URI',trustedTokens.status===200,JSON.stringify(trustedTokens.body));
  const refusal=async(req,cfg=complete)=>(await start('authorize',req,cfg)).response;
  const plainQuery=await refusal(authorizeRequest(rp,null,{redirect_uri:elsewhere}));
  check('An unsigned request with the same redirect URI still needs an exact match: invalid_request',plainQuery.status===400&&plainQuery.body.error==='invalid_request');
  const noneClient=(await register({client_name:'Unsigned RP',redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',response_types:['code'],grant_types:['authorization_code'],scope:'openid mcp:read',request_object_signing_alg:'none'})).body;
  const unsignedObject=await refusal(authorizeRequest(noneClient,unsecured(objectClaims(noneClient,{redirect_uri:elsewhere}))));
  check('A redirect URI in an unsigned Request Object still needs an exact match',unsignedObject.status===400&&unsignedObject.body.error==='invalid_request',JSON.stringify(unsignedObject).slice(0,300));
  const outside=await refusal(authorizeRequest(rp,signed(objectClaims(rp)),{redirect_uri:elsewhere}));
  check('A redirect URI outside the signed object (in the query beside it) still needs an exact match',outside.status===400&&outside.body.error==='invalid_request',JSON.stringify(outside).slice(0,300));
  const otherKey=await refusal(authorizeRequest(rp,signed(objectClaims(rp,{redirect_uri:elsewhere}),createPrivateKey(unsafeFixtureKeys.google))));
  check('A Request Object not signed by the client\'s registered key earns no trust',otherKey.status===400,JSON.stringify(otherKey).slice(0,300));
  const fragment=await refusal(authorizeRequest(rp,signed(objectClaims(rp,{redirect_uri:elsewhere+'#fragment'}))));
  check('A trusted redirect URI must still be an absolute URI without a fragment',fragment.status===400&&fragment.body.error==='invalid_request');
  const dynamicRp=(await register({client_name:'Signed RP',redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',response_types:['code'],grant_types:['authorization_code'],jwks:{keys:[requestJWK]},request_object_signing_alg:'RS256'},dynamic)).body;
  const dynamicSigned=await refusal(authorizeRequest(dynamicRp,signed(objectClaims(dynamicRp,{aud:dynamic.issuer,redirect_uri:elsewhere}))),dynamic);
  check('A profile without the feature requires an exact match even inside a signed Request Object',dynamicSigned.status===400&&dynamicSigned.body.error==='invalid_request',JSON.stringify(dynamicSigned).slice(0,300));

  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' final flows checks passed');
 }finally{await h.close();a.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/final-flows.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n');
