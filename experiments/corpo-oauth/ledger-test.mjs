// The ledger stream (docs/PLAN.md, decision 10): the specifications of features
// already built, proven paragraph by paragraph on the provider's charts with the
// deterministic processors. RFC 7523 (JWT client authentication and the JWT
// bearer authorization grant), RFC 8705 (mutual TLS), RFC 8628 (the device
// authorization grant), RFC 9449 (DPoP), RFC 9101 (JWT-secured authorization
// requests) and draft-ietf-oauth-attestation-based-client-auth-12. Each optional
// feature is on in the complete profile and off in a strict one.
// scenarios/ledger.xml. LEDGER_ONLY=rfc7523,rfc8705 runs some sections only (and
// writes no evidence).
import {actorRuntimes,execFileSync,writeFileSync} from './testing/test-tools.mjs';
import {authorizationURL,authorizationParams} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {createPrivateKey,createPublicKey,generateKeyPairSync,sign,createHmac} from 'node:crypto';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash,b64} from './testing/deterministic-adapters.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {providerMetadata,resourceMetadata,dpopHeader,attestationHeader} from './gateway.mjs';
import {formParameters} from './protocol/transport-core.mjs';
import {encrypt,rsaPrivateJWK,publicPart} from './protocol/jose-encryption.mjs';
import {fetchDocument,dnsIdentity} from './document-fetch.mjs';
import {Adapters} from './adapters.mjs';
import {LabProcessors} from './lab/processors.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/ledger.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const allCases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const only=process.env.LEDGER_ONLY?process.env.LEDGER_ONLY.split(','):null;
const section=id=>id.split('-')[0];
const cases=only?allCases.filter(c=>only.includes(section(c.id))):allCases;
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const runs=name=>!only||only.includes(name);

const rsa=pem=>{const privateKey=createPrivateKey(pem),jwk=createPublicKey(privateKey).export({format:'jwk'});return{privateKey,jwk:{kty:'RSA',n:jwk.n,e:jwk.e}}};
const rs256=(key,header,claims)=>{const message=b64(JSON.stringify({alg:'RS256',...header}))+'.'+b64(JSON.stringify(claims));return message+'.'+sign('RSA-SHA256',Buffer.from(message),key.privateKey).toString('base64url')};
const hs256=(secret,header,claims)=>{const message=b64(JSON.stringify({alg:'HS256',...header}))+'.'+b64(JSON.stringify(claims));return message+'.'+createHmac('sha256',secret).update(message).digest('base64url')};
const unsecured=(header,claims)=>b64(JSON.stringify({alg:'none',...header}))+'.'+b64(JSON.stringify(claims))+'.';
const decode=jwt=>{const [h,c]=jwt.split('.');return{header:JSON.parse(Buffer.from(h,'base64url')),claims:JSON.parse(Buffer.from(c,'base64url'))}};
const thumbprint=key=>hash('{"e":'+JSON.stringify(key.jwk.e)+',"kty":"RSA","n":'+JSON.stringify(key.jwk.n)+'}');
const idp=rsa(unsafeFixtureKeys.rotation),stranger=rsa(unsafeFixtureKeys.encryption),clientKey=rsa(unsafeFixtureKeys.corpo);
const JWT_BEARER='urn:ietf:params:oauth:grant-type:jwt-bearer',ASSERTION_TYPE='urn:ietf:params:oauth:client-assertion-type:jwt-bearer';

for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'ledger/'+engine,authTimeAvailable:true}),h=new Type(a),d=new Scenario(h,a),checks=[],random=createTestEntropy('ledger-input/'+engine);
 const check=(name,condition,detail='')=>{assert.ok(condition,engine+': '+name+' '+detail);if(!checks.includes(name))checks.push(name)};
 const complete=config(undefined,undefined,'complete'),strict=config(undefined,undefined,'oauth21');
 const start=async(cfg,chart,request)=>{d.cfg=cfg;return(await d.start(chart,request)).response};
 const register=async(cfg,metadata)=>{const r=await start(cfg,'register',metadata);assert.equal(r.status,201,JSON.stringify(r.body));return r.body};
 const auth=c=>({client_id:c.client_id,...(c.client_secret?{authMethod:'client_secret_basic',client_secret:c.client_secret}:{authMethod:null})});
 const call=(cfg,input)=>start(cfg,'resource',{rpcId:1,method:'tools/call',params:{name:'whoami'},...input});
 let serial=0;
 // The authorization endpoint through the upstream login and consent; returns the code.
 async function authorize(cfg,client,patch={}){
  const n=++serial,oidc=cfg.features.oidc&&/openid/.test(patch.scope||'');
  const request={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'mcp:read',prompt:'consent',state:'state-'+n,...(oidc?{nonce:'nonce-'+n}:{}),browserBinding:'browser-'+n,flow:'flow-'+n,...patch};
  d.cfg=cfg;const first=await d.start('authorize',request);const google=authorizationURL(first.response);
  assert.equal(google.origin,'https://accounts.google.com',JSON.stringify(first.response));
  const code=a.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google});
  let r=await d.input(first.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:request.browserBinding});
  assert.equal(r.body?.view,'consent',JSON.stringify(r));
  r=await d.input(first.actor,'consent.submit',{csrf:r.body.csrf,approve:true,browserBinding:request.browserBinding});
  const location=authorizationURL(r);assert.ok(location.searchParams.get('code'),JSON.stringify(r));return location.searchParams.get('code');
 }
 try{
  // ---------------- RFC 7523: JWT client authentication and the JWT bearer grant ----------------
  if(runs('rfc7523')){
   // case: rfc7523-jwt-bearer-grant
   const trusted={...complete,jwtBearerIssuers:[{iss:'https://idp.ledger.example',jwks:{keys:[{...idp.jwk,kid:'idp-1',use:'sig',alg:'RS256'}]}}]};
   const grantClient=await register(trusted,{client_name:'Ledger importer',grant_types:[JWT_BEARER],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   check('The complete profile advertises the JWT bearer grant type, and a confidential client registers for it alone',providerMetadata(trusted).grant_types_supported.includes(JWT_BEARER)&&grantClient.grant_types.join()===JWT_BEARER&&grantClient.redirect_uris===undefined,JSON.stringify(grantClient));
   const claims=(patch={})=>({iss:'https://idp.ledger.example',sub:'ledger-user-7',aud:trusted.issuer,exp:a.now()+300,iat:a.now(),jti:random(),...patch});
   const assertion=(patch={},header={kid:'idp-1'},key=idp)=>rs256(key,header,claims(patch));
   const grant=(cfg,client,value,extra={})=>start(cfg,'token',{...auth(client),grant_type:JWT_BEARER,...(value===undefined?{}:{assertion:value}),...extra});
   const issued=await grant(trusted,grantClient,assertion());
   const access=issued.status===200?decode(issued.body.access_token).claims:{};
   const opened=issued.status===200?await call(trusted,{bearer:issued.body.access_token}):{};
   check('A signed assertion from a trusted issuer, about a subject, for this server and unexpired gets an access token for that subject, and no refresh token',issued.status===200&&issued.body.token_type==='Bearer'&&issued.body.refresh_token===undefined&&access.sub==='ledger-user-7'&&access.client_id===grantClient.client_id&&access.aud===trusted.resource&&issued.body.scope==='mcp:read'&&opened.status===200,JSON.stringify(issued.body));
   const toEndpoint=await grant(trusted,grantClient,assertion({aud:[trusted.issuer+'/token','https://elsewhere.example'],'https://idp.ledger.example/department':'imports'}));
   check('The token endpoint URL is accepted as the audience, among others, and claims the server does not define are ignored',toEndpoint.status===200,JSON.stringify(toEndpoint.body));
   const valid=assertion();
   const notSingle=[valid+'.'+valid.split('.')[2],valid+' '+valid,valid+','+valid,'not-a-jwt'];
   const singles=[];for(const value of notSingle)singles.push((await grant(trusted,grantClient,value)).body.error);
   const missing=await grant(trusted,grantClient,undefined);
   check('An assertion that is not a single JWT is invalid_grant, and a request without one invalid_request',singles.every(e=>e==='invalid_grant')&&missing.body.error==='invalid_request',JSON.stringify([singles,missing.body]));
   const wrongClaims=[{iss:'https://unknown.example'},{iss:'https://IDP.ledger.example'},{iss:'https://idp.ledger.example/'},{sub:undefined},{sub:''},{aud:'https://elsewhere.example'},{aud:trusted.issuer.toUpperCase()},{aud:trusted.issuer+'/'},{aud:undefined},{exp:a.now()-1},{exp:undefined},{exp:a.now()+86400},{nbf:a.now()+300}];
   const claimErrors=[];for(const patch of wrongClaims)claimErrors.push((await grant(trusted,grantClient,assertion(patch))).body.error);
   check('An untrusted issuer, an issuer or audience that differs in case or by a trailing slash, no subject, another or no audience, an expired or missing exp, an exp too far ahead and a future nbf are each invalid_grant',claimErrors.every(e=>e==='invalid_grant'),JSON.stringify(claimErrors));
   const nbfPast=await grant(trusted,grantClient,assertion({nbf:a.now()-10}));
   check('An nbf in the past is accepted',nbfPast.status===200,JSON.stringify(nbfPast.body));
   const times=[];for(const patch of [{iat:a.now()+300},{iat:a.now()-2*86400}])times.push((await grant(trusted,grantClient,assertion(patch))).body.error);
   check('An iat in the future, or more than a day in the past, is invalid_grant',times.every(e=>e==='invalid_grant'),JSON.stringify(times));
   const forged=[unsecured({},claims()),assertion({},{kid:'idp-1'},stranger),assertion({},{kid:'idp-1',crit:['urn:example:unknown'],'urn:example:unknown':true}),hs256('idp-secret',{kid:'idp-1'},claims()),assertion({},{kid:'idp-1',typ:'dpop+jwt'})];
   const forgeries=[];for(const value of forged)forgeries.push((await grant(trusted,grantClient,value)).body.error);
   check('An unsecured assertion, one signed by another key, one with a critical header the server does not understand, one with a MAC and one of another type are invalid_grant',forgeries.every(e=>e==='invalid_grant'),JSON.stringify(forgeries));
   const once=assertion(),first=await grant(trusted,grantClient,once),second=await grant(trusted,grantClient,once);
   const noJti=assertion({jti:undefined}),noJtiFirst=await grant(trusted,grantClient,noJti);
   check('An assertion with a jti is used once: a replay is invalid_grant; one without a jti is accepted',first.status===200&&second.body.error==='invalid_grant'&&noJtiFirst.status===200,JSON.stringify([first.body,second.body,noJtiFirst.body]));
   const wrongSecret=await grant(trusted,{...grantClient,client_secret:'not-the-secret'},assertion());
   check('Client credentials present with the grant are validated: a wrong secret is invalid_client even beside a valid assertion',wrongSecret.status===401&&wrongSecret.body.error==='invalid_client',JSON.stringify(wrongSecret));
   const other=await register(trusted,{client_name:'Ledger batch',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const notRegistered=await grant(trusted,other,assertion()),tooWide=await grant(trusted,grantClient,assertion(),{scope:'mcp:read openid'});
   check('A client not registered for the grant is unauthorized_client, and a scope beyond the client\'s is invalid_scope',notRegistered.body.error==='unauthorized_client'&&tooWide.body.error==='invalid_scope',JSON.stringify([notRegistered.body,tooWide.body]));
   const strictRegistration=await start(strict,'register',{grant_types:[JWT_BEARER],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const strictClient=await register(strict,{client_name:'Ledger batch',redirect_uris:['https://ledger.example/callback'],grant_types:['authorization_code'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const strictGrant=await grant({...strict,jwtBearerIssuers:trusted.jwtBearerIssuers},strictClient,assertion());
   const untrustedDeployment=await grant(complete,grantClient,assertion());
   check('A strict profile neither advertises, registers nor accepts the grant (unsupported_grant_type); a deployment that trusts no issuer accepts no assertion',!providerMetadata(strict).grant_types_supported.includes(JWT_BEARER)&&strictRegistration.status===400&&strictGrant.body.error==='unsupported_grant_type'&&untrustedDeployment.body.error==='invalid_grant',JSON.stringify([strictRegistration.body,strictGrant.body,untrustedDeployment.body]));

   // case: rfc7523-client-assertion
   // JWT client authentication (RFC 7523 2.2 and 3).
   const keyed=await register(complete,{client_name:'Ledger exporter',grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',jwks:{keys:[{...clientKey.jwk,kid:'client-key',alg:'RS256',use:'sig'}]},scope:'mcp:read'});
   const clientClaims=(patch={})=>({iss:keyed.client_id,sub:keyed.client_id,aud:complete.issuer,exp:a.now()+300,iat:a.now(),jti:random(),...patch});
   const clientAssertion=(patch={},key=clientKey,header={kid:'client-key'})=>rs256(key,header,clientClaims(patch));
   const authenticate=(value,extra={})=>start(complete,'token',{grant_type:'client_credentials',client_id:keyed.client_id,client_assertion_type:ASSERTION_TYPE,client_assertion:value,...extra});
   const good=await authenticate(clientAssertion({'https://ledger.example/build':'42'}));
   check('A private_key_jwt client authenticates with one signed assertion whose iss and sub are its client_id and whose audience is this server; other claims are ignored',good.status===200&&typeof good.body.access_token==='string',JSON.stringify(good.body));
   const single=clientAssertion(),several=[single+'.'+single.split('.')[2],single+' '+single];
   const severalErrors=[];for(const value of several)severalErrors.push((await authenticate(value)).body.error);
   check('A client assertion that holds more than one JWT is invalid_client',severalErrors.every(e=>e==='invalid_client'),JSON.stringify(severalErrors));
   const identityPatches=[{iss:'https://other.example'},{sub:'another-client'},{iss:keyed.client_id.toUpperCase()},{sub:keyed.client_id.toUpperCase()},{sub:undefined},{iss:undefined}];
   const identityErrors=[];for(const patch of identityPatches)identityErrors.push((await authenticate(clientAssertion(patch))).body.error);
   check('The assertion\'s iss and sub must each be the client_id, compared exactly: another value, one differing in case or none is invalid_client',identityErrors.every(e=>e==='invalid_client'),JSON.stringify(identityErrors));
   const audienceErrors=[];for(const patch of [{aud:'https://elsewhere.example'},{aud:complete.issuer+'/'},{aud:undefined}])audienceErrors.push((await authenticate(clientAssertion(patch))).body.error);
   check('An assertion whose audience does not name this server, exactly, is invalid_client',audienceErrors.every(e=>e==='invalid_client'),JSON.stringify(audienceErrors));
   const timeErrors=[];for(const patch of [{exp:a.now()-1},{exp:undefined},{nbf:a.now()+300},{iat:a.now()+300}])timeErrors.push((await authenticate(clientAssertion(patch))).body.error);
   check('An expired assertion, one without exp, one whose nbf or iat lies in the future is invalid_client',timeErrors.every(e=>e==='invalid_client'),JSON.stringify(timeErrors));
   const reused=clientAssertion(),firstUse=await authenticate(reused),replay=await authenticate(reused);
   const badSignatures=[];for(const value of [clientAssertion({},stranger),unsecured({},clientClaims()),clientAssertion({},clientKey,{kid:'client-key',alg:'HS256'})])badSignatures.push((await authenticate(value)).body.error);
   check('A replayed assertion, an unsecured one and one signed by another key or with another algorithm are invalid_client',firstUse.status===200&&replay.body.error==='invalid_client'&&badSignatures.every(e=>e==='invalid_client'),JSON.stringify([replay.body,badSignatures]));
  }

  // ---------------- RFC 8705: mutual-TLS client authentication and certificate-bound tokens ----------------
  if(runs('rfc8705')){
   // case: rfc8705-mutual-tls
   const certificate=(trusted,{subject='O=Ledger,CN=jobs.ledger.example',names=['jobs.ledger.example'],serial='1'}={})=>({thumbprint:hash('certificate:'+subject+names.join(',')+trusted+serial),subject,dnsNames:names,trusted});
   const both=await start(complete,'register',{grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_subject_dn:'O=Ledger,CN=jobs.ledger.example',tls_client_auth_san_dns:'jobs.ledger.example',scope:'mcp:read'});
   const neither=await start(complete,'register',{grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',scope:'mcp:read'});
   const stray=await start(complete,'register',{grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',tls_client_auth_san_dns:'jobs.ledger.example',scope:'mcp:read'});
   check('A tls_client_auth client registers exactly one certificate subject: both a subject DN and a DNS name, or neither, is invalid_client_metadata, and another method registers none',both.status===400&&both.body.error==='invalid_client_metadata'&&neither.status===400&&neither.body.error==='invalid_client_metadata'&&stray.status===400,JSON.stringify([both.body,neither.body,stray.body]));
   const jobs=await register(complete,{client_name:'Ledger jobs',grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_subject_dn:'O=Ledger,CN=jobs.ledger.example',tls_client_certificate_bound_access_tokens:true,scope:'mcp:read'});
   const credentials=(extra)=>start(complete,'token',{grant_type:'client_credentials',scope:'mcp:read',authMethod:null,...extra});
   const good=await credentials({client_id:jobs.client_id,clientCertificate:certificate(true)});
   const anonymous=await credentials({clientCertificate:certificate(true)});
   check('A client whose trusted certificate matches its registered subject DN authenticates with the certificate and its client_id; without the client_id the request is invalid_client',good.status===200&&anonymous.status!==200&&anonymous.body.error==='invalid_client',JSON.stringify([good.body,anonymous.body]));
   const mismatches=[];for(const extra of [{},{clientCertificate:certificate(true,{subject:'O=Ledger,CN=reports.ledger.example'})},{clientCertificate:certificate(false)},{clientCertificate:certificate(true),client_secret:'also-a-secret',authMethod:'client_secret_post'}])mismatches.push((await credentials({client_id:jobs.client_id,...extra})).body.error);
   check('No certificate, a certificate that is not the one expected for the client_id, an untrusted one, or a second credential beside it is invalid_client',mismatches.every(e=>e==='invalid_client'),JSON.stringify(mismatches));
   const bound=good.body.access_token,cnf=decode(bound).claims.cnf||{};
   check('The access token is bound to the certificate by an x5t#S256 confirmation: the base64url SHA-256 thumbprint, without padding or whitespace',cnf['x5t#S256']===certificate(true).thumbprint&&/^[A-Za-z0-9_-]{43}$/.test(cnf['x5t#S256']),JSON.stringify(cnf));
   const same=await call(complete,{bearer:bound,clientCertificate:certificate(true)}),otherCert=await call(complete,{bearer:bound,clientCertificate:certificate(true,{serial:'2'})}),noCert=await call(complete,{bearer:bound});
   check('The resource takes the bound token only over a connection with the same certificate: another certificate or none is 401 with invalid_token',same.status===200&&[otherCert,noCert].every(r=>r.status===401&&r.body.error==='invalid_token'&&/error="invalid_token"/.test(r.headers['WWW-Authenticate'])),JSON.stringify([same.status,otherCert,noCert.status]));
   // A public client: no client authentication, a self-signed certificate for binding only.
   const app=await register(complete,{client_name:'Ledger desktop',application_type:'native',redirect_uris:['http://127.0.0.1/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token'],tls_client_certificate_bound_access_tokens:true,scope:'mcp:read'});
   const instance=certificate(false,{subject:'CN=ledger-desktop-instance',names:[],serial:'self'});
   const verifier=a.random()+a.random(),code=await authorize(complete,app,{code_challenge:hash(verifier),code_challenge_method:'S256'});
   const tokens=await start(complete,'token',{grant_type:'authorization_code',code,code_verifier:verifier,redirect_uri:app.redirect_uris[0],client_id:app.client_id,authMethod:null,clientCertificate:instance});
   const refreshRecord=tokens.status===200?[...a.records].map(([k,r])=>[JSON.parse(k),r]).find(([[namespace,key]])=>namespace==='refresh'&&key===hash(tokens.body.refresh_token)):null;
   check('A public client with a self-signed certificate it does not authenticate with gets an access token and a refresh token bound to that certificate',tokens.status===200&&decode(tokens.body.access_token).claims.cnf?.['x5t#S256']===instance.thumbprint&&refreshRecord?.[1].value.cnf?.['x5t#S256']===instance.thumbprint,JSON.stringify([tokens.body,refreshRecord?.[1].value.cnf]));
   const refresh=(extra)=>start(complete,'token',{grant_type:'refresh_token',refresh_token:tokens.body.refresh_token,client_id:app.client_id,authMethod:null,...extra});
   const withoutCert=await refresh({}),withOther=await refresh({clientCertificate:certificate(false,{subject:'CN=thief',names:[],serial:'x'})}),withSame=await refresh({clientCertificate:instance});
   check('The bound refresh token refreshes only with the same certificate, and its successor stays bound',withoutCert.body.error==='invalid_grant'&&withOther.body.error==='invalid_grant'&&withSame.status===200&&decode(withSame.body.access_token).claims.cnf?.['x5t#S256']===instance.thumbprint&&(await start(complete,'token',{grant_type:'refresh_token',refresh_token:withSame.body.refresh_token,client_id:app.client_id,authMethod:null})).body.error==='invalid_grant',JSON.stringify([withoutCert.body,withOther.body,withSame.body]));
  }

  // ---------------- RFC 8628: the device authorization grant, server side ----------------
  if(runs('rfc8628')){
   // case: rfc8628-device-server
   const DEVICE='urn:ietf:params:oauth:grant-type:device_code';
   const tv=await register(complete,{client_name:'Ledger TV',grant_types:[DEVICE],token_endpoint_auth_method:'none',scope:'mcp:read'});
   const deviceAuthorization=(req,cfg=complete)=>start(cfg,'device-authorization',{authMethod:null,...req});
   const poll=(req,cfg=complete)=>start(cfg,'token',{grant_type:DEVICE,authMethod:null,...req});
   const nameless=await deviceAuthorization({});
   check('The device authorization endpoint must know the client: a request with neither a client_id nor client authentication is invalid_client',nameless.status===400&&nameless.body.error==='invalid_client',JSON.stringify(nameless));
   const parsed=formParameters('client_id='+encodeURIComponent(tv.client_id)+'&scope=&display=tv&device_model=ledger-9','/device_authorization');
   let repeated='';try{formParameters('client_id=a&client_id=b','/device_authorization')}catch(error){repeated=error.message}
   const fromParsed=await deviceAuthorization(parsed);
   check('At the device authorization endpoint a parameter without a value counts as omitted, an unknown one is ignored and a repeated one is refused',JSON.stringify(Object.keys(parsed))==='["client_id"]'&&repeated==='Duplicate parameter'&&fromParsed.status===200&&typeof fromParsed.body.device_code==='string',JSON.stringify([parsed,repeated,fromParsed.body]));
   const issued=fromParsed.body;
   const noCode=await poll({client_id:tv.client_id}),noClient=await poll({device_code:issued.device_code});
   check('A poll without a device_code is invalid_request, and one without a client_id invalid_client',noCode.body.error==='invalid_request'&&noClient.body.error==='invalid_client',JSON.stringify([noCode.body,noClient.body]));
   const console_=await register(complete,{client_name:'Ledger console',grant_types:[DEVICE],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const unauthenticated=await deviceAuthorization({client_id:console_.client_id}),wrongSecret=await deviceAuthorization({client_id:console_.client_id,authMethod:'client_secret_basic',client_secret:'not-it'});
   const authenticated=await deviceAuthorization(auth(console_));
   const unauthenticatedPoll=await poll({client_id:console_.client_id,device_code:authenticated.body.device_code}),authenticatedPoll=await poll({...auth(console_),device_code:authenticated.body.device_code});
   check('A device client that was issued credentials authenticates at both endpoints: without them, or with a wrong secret, it is invalid_client',unauthenticated.body.error==='invalid_client'&&wrongSecret.body.error==='invalid_client'&&authenticated.status===200&&unauthenticatedPoll.body.error==='invalid_client'&&authenticatedPoll.body.error==='authorization_pending',JSON.stringify([unauthenticated.body,wrongSecret.body,authenticated.body,unauthenticatedPoll.body,authenticatedPoll.body]));
   // Rate limiting of user codes (RFC 8628 5.1).
   const page=(userCode,browserBinding,cfg=complete)=>start(cfg,'device-verification',{user_code:userCode,browserBinding,flow:random()});
   const guesser=random(),guesses=[];
   for(const code of ['BBBB-BBBB','BBBB-BBBC','BBBB-BBBD','BBBB-BBBF','BBBB-BBBG'])guesses.push((await page(code,guesser)).status);
   const sixth=await page(issued.user_code,guesser);
   await h.advance(61);
   const later=await page(issued.user_code,guesser);
   check('Each browser may try five user codes a minute: the sixth, even a right one, is refused with a request to wait (429) and no code is looked up; a minute later it may try again',guesses.every(s=>s===400)&&sixth.status===429&&sixth.body.error==='slow_down'&&[200,302].includes(later.status)&&later.body?.view!=='device_code',JSON.stringify([guesses,sixth,later.status,later.body?.view]));
   await h.advance(61);const tight={...complete,userCodeAttemptsPerMinute:3};
   const spread=[];for(let i=0;i<3;i++)spread.push((await page('BBBB-BBBB',random(),tight)).status);
   const fresh=await page('BBBB-BBBB',random(),tight);
   check('The endpoint as a whole is limited too: past its budget for the minute a browser that tried nothing yet is asked to wait',spread.every(s=>s===400)&&fresh.status===429,JSON.stringify([spread,fresh.status]));
  }

  // ---------------- RFC 9449: DPoP ----------------
  if(runs('rfc9449')){
   const holder=rsa(unsafeFixtureKeys.google),otherHolder=rsa(unsafeFixtureKeys['self-issued']);
   const proof=(key,patch={},header={})=>rs256(key,{typ:'dpop+jwt',jwk:key.jwk,...header},{htm:'POST',htu:complete.issuer+'/token',iat:a.now(),jti:random(),...patch});
   const service=await register(complete,{client_name:'Ledger agent',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read',dpop_bound_access_tokens:true});
   const token=(extra,cfg=complete,client=service)=>start(cfg,'token',{...auth(client),grant_type:'client_credentials',scope:'mcp:read',...extra});
   // case: rfc9449-proof-checks
   const missing=[{typ:undefined},{alg:undefined},{jwk:undefined}].map(header=>proof(holder,{},header)).concat(['jti','htm','htu','iat'].map(name=>proof(holder,{[name]:undefined})));
   const missingErrors=[];for(const value of missing)missingErrors.push((await token({dpop:value})).body.error);
   check('A proof whose header lacks typ, alg or jwk, or whose payload lacks jti, htm, htu or iat, is invalid_dpop_proof',missingErrors.every(e=>e==='invalid_dpop_proof'),JSON.stringify(missingErrors));
   const good=proof(holder),malformed=[good+'.'+good.split('.')[2],good.split('.').slice(0,2).join('.'),'not a jwt',''];
   const malformedErrors=[];for(const value of malformed)malformedErrors.push((await token({dpop:value})).body.error);
   check('A DPoP header that is not a single well-formed JWT is invalid_dpop_proof',malformedErrors.every(e=>e==='invalid_dpop_proof'),JSON.stringify(malformedErrors));
   const algorithms=[unsecured({typ:'dpop+jwt',jwk:holder.jwk},{htm:'POST',htu:complete.issuer+'/token',iat:a.now(),jti:random()}),hs256('shared',{typ:'dpop+jwt',jwk:holder.jwk},{htm:'POST',htu:complete.issuer+'/token',iat:a.now(),jti:random()}),proof(holder,{},{alg:'PS256'}),proof(holder,{},{typ:'jwt'})];
   const algorithmErrors=[];for(const value of algorithms)algorithmErrors.push((await token({dpop:value})).body.error);
   check('A proof signed with none or an HMAC, one naming an algorithm the server does not accept, and one of another type are invalid_dpop_proof',algorithmErrors.every(e=>e==='invalid_dpop_proof'),JSON.stringify(algorithmErrors));
   const privateJWK={...holder.privateKey.export({format:'jwk'})};
   const withPrivate=await token({dpop:rs256(holder,{typ:'dpop+jwt',jwk:privateJWK},{htm:'POST',htu:complete.issuer+'/token',iat:a.now(),jti:random()})});
   check('A proof whose jwk holds a private key is invalid_dpop_proof',withPrivate.body.error==='invalid_dpop_proof',JSON.stringify(withPrivate.body));
   const variants=['HTTPS://CORPO.DEV/token','https://corpo.dev:443/token','https://corpo.dev/token?x=1','https://corpo.dev/token#here','https://corpo.dev/%74oken'];
   const variantStatus=[];for(const htu of variants)variantStatus.push((await token({dpop:proof(holder,{htu})})).status);
   const otherPath=await token({dpop:proof(holder,{htu:'https://corpo.dev/token/'})}),otherPort=await token({dpop:proof(holder,{htu:'https://corpo.dev:8443/token'})});
   check('htu is compared after syntax and scheme normalization, without query and fragment: case, the default port and an encoded unreserved character still match; another path or port does not',complete.issuer==='https://corpo.dev'&&variantStatus.every(s=>s===200)&&otherPath.body.error==='invalid_dpop_proof'&&otherPort.body.error==='invalid_dpop_proof',JSON.stringify([variantStatus,otherPath.body,otherPort.body]));
   const extra=await token({dpop:proof(holder,{'https://ledger.example/device':'tv'},{kid:'instance-1','x-profile':'ledger'})});
   check('A proof may carry other claims and header parameters',extra.status===200&&extra.body.token_type==='DPoP',JSON.stringify(extra.body));
   const stale=await token({dpop:proof(holder,{iat:a.now()-120})}),future=await token({dpop:proof(holder,{iat:a.now()+120})}),once=proof(holder),first=await token({dpop:once}),again=await token({dpop:once});
   check('A proof is accepted only within a minute of its iat, and only once',stale.body.error==='invalid_dpop_proof'&&future.body.error==='invalid_dpop_proof'&&first.status===200&&again.body.error==='invalid_dpop_proof',JSON.stringify([stale.body,future.body,again.body]));
   const p1=proof(holder),p2=proof(holder);
   const joined=dpopHeader({headers:{dpop:p1+', '+p2}}),counted=dpopHeader({headers:{dpop:p1},rawHeaders:['DPoP',p1,'dpop',p2]}),singleHeader=dpopHeader({headers:{dpop:p1},rawHeaders:['DPoP',p1]});
   const repeatedAtToken=await token({dpop:joined});
   check('More than one DPoP header field reaches the charts as an empty proof, which the token endpoint refuses with invalid_dpop_proof',joined===''&&counted===''&&singleHeader===p1&&repeatedAtToken.body.error==='invalid_dpop_proof',JSON.stringify([joined,counted,repeatedAtToken.body]));
   // case: rfc9449-resource
   const issued=(await token({dpop:proof(holder)})).body.access_token;
   const resourceProof=(key,patch={})=>proof(key,{htu:complete.resource,ath:hash(issued),...patch});
   const dpopCall=(dpop,bearer=issued)=>call(complete,{bearer,scheme:'DPoP',...(dpop===undefined?{}:{dpop})});
   const accepted=await dpopCall(resourceProof(holder));
   const replayed=resourceProof(holder);await dpopCall(replayed);
   const proofFailures=[await dpopCall(undefined),await dpopCall(resourceProof(holder,{ath:undefined})),await dpopCall(resourceProof(holder,{ath:hash('another token')})),await dpopCall(resourceProof(holder,{iat:a.now()-300})),await dpopCall(replayed),await dpopCall(resourceProof(holder,{htu:complete.issuer+'/token'})),await dpopCall('')];
   const dpopError=r=>(/DPoP [^,]*(?:, [a-z_]+="[^"]*")*/.exec(r.headers['WWW-Authenticate'].slice(r.headers['WWW-Authenticate'].indexOf(', DPoP ')+2))||[''])[0];
   check('The resource takes the bound token only with a valid proof: none, one without ath or with the ath of another token, a stale, replayed or misdirected proof and an empty one are each 401 with invalid_dpop_proof in the DPoP challenge',accepted.status===200&&proofFailures.every(r=>r.status===401&&/error="invalid_dpop_proof"/.test(dpopError(r))&&r.body.error==='invalid_dpop_proof'),JSON.stringify(proofFailures.map(r=>[r.status,r.headers['WWW-Authenticate']])));
   const otherKey=await dpopCall(resourceProof(otherHolder));
   check('A valid proof by a key the token is not bound to is 401 with invalid_token in the DPoP challenge',otherKey.status===401&&/error="invalid_token"/.test(dpopError(otherKey))&&otherKey.body.error==='invalid_token',JSON.stringify(otherKey));
   const asBearer=await call(complete,{bearer:issued}),challenge=asBearer.headers['WWW-Authenticate'],bearerPart=challenge.slice(0,challenge.indexOf(', DPoP '));
   check('A DPoP-bound token presented as a bearer token is refused, and only the Bearer challenge, the scheme the request used, carries the error',asBearer.status===401&&/error="invalid_token"/.test(bearerPart)&&!/error=/.test(dpopError(asBearer)),challenge);
   const nothing=await call(complete,{bearer:''});
   check('A request with no credentials gets both challenges without error information',nothing.status===401&&!/error=/.test(nothing.headers['WWW-Authenticate'])&&/^Bearer .*, DPoP algs="RS256"/.test(nothing.headers['WWW-Authenticate']),nothing.headers['WWW-Authenticate']);
   check('The resource challenges with the WWW-Authenticate header of a 401 and never with Proxy-Authenticate',[asBearer,nothing,otherKey,...proofFailures].every(r=>r.status===401&&typeof r.headers['WWW-Authenticate']==='string'&&!Object.keys(r.headers).some(k=>/^proxy-/i.test(k))));
   const introspector=await register(complete,{client_name:'Ledger resource',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const introspected=await start({...complete,introspectionClientIds:[introspector.client_id]},'introspect',{...auth(introspector),token:issued});
   check('A DPoP-bound access token lives five minutes, so pre-generated proofs serve no longer',decode(issued).claims.exp-decode(issued).claims.iat===300,JSON.stringify(decode(issued).claims));
   check('Introspecting a DPoP-bound access token gives its key\'s thumbprint in cnf.jkt and token_type DPoP',introspected.status===200&&introspected.body.active===true&&introspected.body.token_type==='DPoP'&&introspected.body.cnf?.jkt===thumbprint(holder),JSON.stringify(introspected.body));
   // case: rfc9449-nonce
   const nonces={...complete,dpopNonce:true};
   const unnonced=await token({dpop:proof(holder)},nonces);
   const supplied=unnonced.headers['DPoP-Nonce'];
   check('A deployment that requires nonces answers a proof without one with 400 use_dpop_nonce and one DPoP-Nonce header holding a fresh nonce',unnonced.status===400&&unnonced.body.error==='use_dpop_nonce'&&typeof supplied==='string'&&/^[\x21\x23-\x5b\x5d-\x7e]{32,}$/.test(supplied)&&Object.keys(unnonced.headers).filter(k=>k.toLowerCase()==='dpop-nonce').length===1,JSON.stringify(unnonced));
   const secondNonce=(await token({dpop:proof(holder)},nonces)).headers['DPoP-Nonce'];
   check('Each nonce is a new random value, unpredictable from the last',secondNonce!==supplied&&secondNonce.length>=32,JSON.stringify([supplied,secondNonce]));
   const nonced=await token({dpop:proof(holder,{nonce:supplied})},nonces);
   const next=nonced.headers?.['DPoP-Nonce'],following=await token({dpop:proof(holder,{nonce:next})},nonces);
   check('A proof with the supplied nonce gets its token, and the response supplies the next nonce, which the following request uses',nonced.status===200&&typeof next==='string'&&next!==supplied&&following.status===200,JSON.stringify([nonced,following.body]));
   const otherClient=await register(complete,{client_name:'Ledger other agent',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read',dpop_bound_access_tokens:true});
   const theirs=(await token({dpop:proof(holder)},nonces,otherClient)).headers['DPoP-Nonce'];
   const wrongNonces=[await token({dpop:proof(holder,{nonce:'made-up-nonce'})},nonces),await token({dpop:proof(holder,{nonce:theirs})},nonces)];
   const old=(await token({dpop:proof(holder)},nonces)).headers['DPoP-Nonce'];await h.advance(301);
   wrongNonces.push(await token({dpop:proof(holder,{nonce:old})},nonces));
   check('A nonce the server did not supply, one it supplied to another client, or one older than five minutes is refused with use_dpop_nonce and a new nonce',wrongNonces.every(r=>r.status===400&&r.body.error==='use_dpop_nonce'&&typeof r.headers['DPoP-Nonce']==='string'&&![supplied,theirs,old].includes(r.headers['DPoP-Nonce'])),JSON.stringify(wrongNonces.map(r=>r.body)));
   const withoutRequirement=await token({dpop:proof(holder)}),strictNonce=await start({...strict,dpopNonce:true},'token',{...auth(await register(strict,{client_name:'Ledger strict',redirect_uris:['https://ledger.example/callback'],grant_types:['authorization_code'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'})),grant_type:'authorization_code',code:'none',redirect_uri:'https://ledger.example/callback',code_verifier:'v'.repeat(43),dpop:proof(holder)});
   check('A deployment that does not ask for nonces, or a strict profile, takes proofs without one',withoutRequirement.status===200&&strictNonce.body.error!=='use_dpop_nonce',JSON.stringify([withoutRequirement.body,strictNonce.body]));
   // case: rfc9449-code-binding
   const app=await register(complete,{client_name:'Ledger app',application_type:'native',redirect_uris:['http://127.0.0.1/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token'],scope:'mcp:read'});
   const redeem=async(patch,dpop)=>{const verifier=a.random()+a.random(),code=await authorize(complete,app,{code_challenge:hash(verifier),code_challenge_method:'S256',...patch});return start(complete,'token',{grant_type:'authorization_code',code,code_verifier:verifier,redirect_uri:app.redirect_uris[0],client_id:app.client_id,authMethod:null,...(dpop?{dpop}:{})})};
   const boundCode=await redeem({dpop_jkt:thumbprint(holder)},proof(holder)),noProof=await redeem({dpop_jkt:thumbprint(holder)}),wrongKey=await redeem({dpop_jkt:thumbprint(holder)},proof(otherHolder));
   check('A code requested with dpop_jkt is redeemed only with a proof by that key: no proof, or a proof by another key, is invalid_grant',boundCode.status===200&&noProof.body.error==='invalid_grant'&&wrongKey.body.error==='invalid_grant',JSON.stringify([boundCode.body,noProof.body,wrongKey.body]));
   // An error found before sign-in reaches the client after it (authorize.scxml#pendingError).
   d.cfg=complete;const jktBrowser=random(),jktStart=await d.start('authorize',{client_id:app.client_id,redirect_uri:app.redirect_uris[0],response_type:'code',scope:'mcp:read',state:'s',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',dpop_jkt:'not-a-thumbprint',browserBinding:jktBrowser,flow:random()});
   let badJkt=jktStart.response;const jktLogin=authorizationURL(badJkt);
   if(jktLogin.origin==='https://accounts.google.com')badJkt=await d.input(jktStart.actor,'google.callback',{state:jktLogin.searchParams.get('state'),code:a.issueGoogleCode(jktLogin.searchParams.get('nonce'),{},jktLogin.searchParams.get('code_challenge'),{authorization:jktLogin}),browserBinding:jktBrowser});
   check('A dpop_jkt that is not a JWK SHA-256 thumbprint is refused at the authorization endpoint with invalid_request',authorizationParams(badJkt).get('error')==='invalid_request',JSON.stringify(badJkt).slice(0,300));
   const refreshed=extra=>start(complete,'token',{grant_type:'refresh_token',refresh_token:boundCode.body.refresh_token,client_id:app.client_id,authMethod:null,...extra});
   const unproven=await refreshed({}),proven=await refreshed({dpop:proof(holder)});
   check('A public client that redeems its code with a proof gets a refresh token bound to that key: refreshing it needs a proof by the same key',typeof boundCode.body.refresh_token==='string'&&unproven.body.error==='invalid_grant'&&proven.status===200,JSON.stringify([unproven.body,proven.body]));
   const optional=await redeem({},proof(holder));
   check('dpop_jkt is optional: a code requested without it, with PKCE, redeems with or without a proof',optional.status===200&&(await redeem({})).status===200,JSON.stringify(optional.body));
  }

  // ---------------- draft-ietf-oauth-attestation-based-client-auth-12 ----------------
  if(runs('client')){
   const attester=rsa(unsafeFixtureKeys['self-issued']),instance=rsa(unsafeFixtureKeys.google),otherInstance=rsa(unsafeFixtureKeys.rotation);
   const trusted={...complete,clientAttesters:[{iss:'https://attester.example',jwks:{keys:[{...attester.jwk,kid:'attester-1',use:'sig'}]}}]};
   const attestation=(client,{by=attester,header={},key=instance,...claims}={})=>rs256(by,{typ:'oauth-client-attestation+jwt',kid:'attester-1',...header},{iss:'https://attester.example',sub:client.client_id,exp:a.now()+3600,iat:a.now(),cnf:{jwk:key.jwk},...claims});
   const pop=({by=instance,header={},...claims}={})=>rs256(by,{typ:'oauth-client-attestation-pop+jwt',...header},{aud:trusted.issuer,jti:random(),iat:a.now(),...claims});
   const dpopProof=(key,patch={})=>rs256(key,{typ:'dpop+jwt',jwk:key.jwk},{htm:'POST',htu:trusted.issuer+'/token',iat:a.now(),jti:random(),...patch});
   const credentials=(client,extra,cfg=trusted)=>start(cfg,'token',{grant_type:'client_credentials',scope:'mcp:read',authMethod:null,...extra});
   // case: client-attestation-12-method
   const metadata=providerMetadata(trusted),strictMetadata=providerMetadata(strict);
   check('The complete profile advertises attest_jwt_client_auth at its authenticated endpoints and attest_jwt_client_auth_dpop at the token endpoint, the challenge endpoint and the algorithms it accepts for attestations and their proofs; a strict profile none of it',metadata.token_endpoint_auth_methods_supported.includes('attest_jwt_client_auth')&&metadata.token_endpoint_auth_methods_supported.includes('attest_jwt_client_auth_dpop')&&metadata.revocation_endpoint_auth_methods_supported.includes('attest_jwt_client_auth')&&metadata.introspection_endpoint_auth_methods_supported.includes('attest_jwt_client_auth')&&metadata.challenge_endpoint===trusted.issuer+'/challenge'&&metadata.client_attestation_signing_alg_values_supported.includes('RS256')&&metadata.client_attestation_pop_signing_alg_values_supported.includes('RS256')&&!strictMetadata.token_endpoint_auth_methods_supported.includes('attest_jwt_client_auth')&&strictMetadata.challenge_endpoint===undefined,JSON.stringify(metadata));
   const attested=await register(trusted,{client_name:'Ledger instance',grant_types:['client_credentials'],token_endpoint_auth_method:'attest_jwt_client_auth',client_attestation_signing_alg_values_supported:['RS256','ES256'],client_attestation_pop_signing_alg_values_supported:['RS256'],client_attestation_pop_methods_supported:['attestation_pop_jwt'],scope:'mcp:read'});
   const badMetadata=[];for(const patch of [{client_attestation_signing_alg_values_supported:['none']},{client_attestation_pop_signing_alg_values_supported:['HS256']},{client_attestation_pop_signing_alg_values_supported:['none']},{client_attestation_pop_methods_supported:['carrier_pigeon']},{client_attestation_pop_methods_supported:'attestation_pop_jwt'}])badMetadata.push((await start(trusted,'register',{grant_types:['client_credentials'],token_endpoint_auth_method:'attest_jwt_client_auth',scope:'mcp:read',...patch})).body.error);
   check('A client registers for attest_jwt_client_auth with the attestation metadata of section 11, and no secret; none among its attestation algorithms, a symmetric or none algorithm for its proofs, or a proof method outside the registry is invalid_client_metadata',attested.token_endpoint_auth_method==='attest_jwt_client_auth'&&attested.client_secret===undefined&&JSON.stringify(attested.client_attestation_pop_methods_supported)==='["attestation_pop_jwt"]'&&badMetadata.every(e=>e==='invalid_client_metadata'),JSON.stringify([attested,badMetadata]));
   const named=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop()});
   const unnamed=await credentials(attested,{clientAttestation:attestation(attested),clientAttestationPoP:pop()});
   check('With a Client Attestation of a trusted attester and a PoP JWT signed by the instance key the client authenticates, with its client_id or without one, the attestation\'s sub naming it',named.status===200&&unnamed.status===200&&decode(unnamed.body.access_token).claims.client_id===attested.client_id,JSON.stringify([named.body,unnamed.body]));
   const other=await register(trusted,{client_name:'Ledger other instance',grant_types:['client_credentials'],token_endpoint_auth_method:'attest_jwt_client_auth',scope:'mcp:read'});
   const identity=[await credentials(attested,{client_id:other.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop()}),await credentials(attested,{client_id:attested.client_id,authMethod:'client_secret_post',client_secret:'s',clientAttestation:attestation(attested),clientAttestationPoP:pop()}),await credentials(attested,{client_id:attested.client_id}),await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested)})];
   check('A client_id other than the attestation\'s sub, a secret beside it, no attestation, or an attestation without a proof is invalid_client',identity.every(r=>r.body.error==='invalid_client'),JSON.stringify(identity.map(r=>r.body)));
   const shapes=[attestation(attested,{iat:undefined}),attestation(attested,{exp:undefined}),attestation(attested,{exp:a.now()-1}),attestation(attested,{sub:undefined}),attestation(attested,{cnf:undefined}),attestation(attested,{cnf:{jkt:thumbprint(instance)}}),attestation(attested,{header:{typ:'jwt'}}),attestation(attested,{iss:'https://unknown-attester.example'}),attestation(attested,{iat:a.now()+300})];
   const shapeErrors=[];for(const value of shapes)shapeErrors.push((await credentials(attested,{client_id:attested.client_id,clientAttestation:value,clientAttestationPoP:pop()})).body.error);
   check('The Client Attestation must be a JWT of type oauth-client-attestation+jwt from a known attester with sub, exp, iat and a cnf holding a jwk: without iat, exp, sub or cnf.jwk, expired, of another type, from an unknown attester or issued in the future it is invalid_client',shapeErrors.every(e=>e==='invalid_client'),JSON.stringify(shapeErrors));
   const signatures=[attestation(attested,{by:stranger}),unsecured({typ:'oauth-client-attestation+jwt',kid:'attester-1'},{iss:'https://attester.example',sub:attested.client_id,exp:a.now()+3600,iat:a.now(),cnf:{jwk:instance.jwk}}),hs256('attester-secret',{typ:'oauth-client-attestation+jwt',kid:'attester-1'},{iss:'https://attester.example',sub:attested.client_id,exp:a.now()+3600,iat:a.now(),cnf:{jwk:instance.jwk}})];
   const signatureErrors=[];for(const value of signatures)signatureErrors.push((await credentials(attested,{client_id:attested.client_id,clientAttestation:value,clientAttestationPoP:pop()})).body.error);
   check('The attestation\'s signature must verify with the attester\'s key: one signed by another key, an unsecured one and one protected by a MAC are invalid_client',signatureErrors.every(e=>e==='invalid_client'),JSON.stringify(signatureErrors));
   const privateCnf=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested,{key:{jwk:{...instance.privateKey.export({format:'jwk'})}}}),clientAttestationPoP:pop()});
   check('A cnf key that holds a private key is invalid_client',privateCnf.body.error==='invalid_client',JSON.stringify(privateCnf.body));
   const ignored=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested,{'https://attester.example/integrity':'strong',software_version:'9.1'}),clientAttestationPoP:pop({'https://ledger.example/session':'s-1'})});
   check('Claims the server does not understand are ignored in the attestation and in its PoP',ignored.status===200,JSON.stringify(ignored.body));
   const stale=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested,{iat:a.now()-2*86400}),clientAttestationPoP:pop()});
   const youngEnough=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested,{iat:a.now()-3600}),clientAttestationPoP:pop()});
   check('An attestation older than the deployment\'s freshness policy (a day) is refused with 400 use_fresh_attestation; a younger one is accepted',stale.status===400&&stale.body.error==='use_fresh_attestation'&&youngEnough.status===200,JSON.stringify([stale,youngEnough.body]));
   const reused=pop();await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:reused});
   const pops=[pop({header:{typ:'jwt'}}),pop({by:otherInstance}),pop({aud:'https://elsewhere.example'}),pop({aud:undefined}),pop({jti:undefined}),pop({iat:undefined}),pop({iat:a.now()-600}),reused,unsecured({typ:'oauth-client-attestation-pop+jwt'},{aud:trusted.issuer,jti:random(),iat:a.now()}),hs256('instance-secret',{typ:'oauth-client-attestation-pop+jwt'},{aud:trusted.issuer,jti:random(),iat:a.now()})];
   const popErrors=[];for(const value of pops)popErrors.push((await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:value})).body.error);
   check('The PoP JWT must be of type oauth-client-attestation-pop+jwt, signed with an asymmetric algorithm by the key in the attestation\'s cnf, for this issuer, with a jti and a recent iat, and used once: each other PoP is invalid_client',popErrors.every(e=>e==='invalid_client'),JSON.stringify(popErrors));
   // The seen-values store keeps each PoP jti for its window and lets it go after (the maintenance cycle's collection).
   const seenPops=()=>[...a.records].filter(([k])=>{const [namespace,key]=JSON.parse(k);return namespace==='client-assertions'&&key.includes('\nattestation-pop\n')}).length;
   const before=seenPops(),early=await a.perform('urn:corpo:store','collect-budget',{now:a.now()},'ledger');const during=seenPops();
   await h.advance(601);const collected=await a.perform('urn:corpo:store','collect-budget',{now:a.now()},'ledger');
   check('Each PoP jti is remembered for its window and deleted once past it, when the maintenance cycle collects expired records',before>0&&during===before&&seenPops()===0&&collected[1].removed>=before,JSON.stringify([before,during,seenPops(),early,collected]));
   const value=attestation(attested);
   const headerCases=[attestationHeader({headers:{'oauth-client-attestation':value+', '+value}},'oauth-client-attestation'),attestationHeader({headers:{'oauth-client-attestation':value+';v=1'}},'oauth-client-attestation'),attestationHeader({headers:{'oauth-client-attestation':value},rawHeaders:['OAuth-Client-Attestation',value,'oauth-client-attestation',value]},'oauth-client-attestation'),attestationHeader({headers:{'oauth-client-attestation':'"'+value+'"'}},'oauth-client-attestation')];
   const kept=attestationHeader({headers:{'oauth-client-attestation':' '+value},rawHeaders:['OAuth-Client-Attestation',' '+value]},'oauth-client-attestation');
   const empty=await credentials(attested,{client_id:attested.client_id,clientAttestation:'',clientAttestationPoP:pop()});
   check('Each attestation header is one Structured Field token without parameters, present once: a repeated header, a list, a parameter or a string reaches the charts empty and is invalid_client',headerCases.every(v=>v==='')&&kept===value&&empty.body.error==='invalid_client',JSON.stringify([headerCases,empty.body]));
   // case: client-attestation-12-challenge
   const challenged={...trusted,attestationChallenge:true};
   const fetched=await start(challenged,'attestation-challenge',{}),fetchedAgain=await start(challenged,'attestation-challenge',{});
   const fromEndpoint=fetched.body.attestation_challenge;
   check('The challenge endpoint answers 200 with a fresh, random attestation_challenge in an uncacheable JSON response',fetched.status===200&&typeof fromEndpoint==='string'&&fromEndpoint.length>=32&&fromEndpoint!==fetchedAgain.body.attestation_challenge&&/no-store/.test(fetched.headers['Cache-Control']),JSON.stringify(fetched));
   const noChallenge=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop()},challenged);
   const fresh=noChallenge.headers?.['OAuth-Client-Attestation-Challenge'];
   check('A deployment that requires challenges answers a PoP without one with 400 use_attestation_challenge and a fresh challenge in the OAuth-Client-Attestation-Challenge header',noChallenge.status===400&&noChallenge.body.error==='use_attestation_challenge'&&typeof fresh==='string'&&fresh.length>=32,JSON.stringify(noChallenge));
   const withEndpointChallenge=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop({challenge:fromEndpoint})},challenged);
   const withErrorChallenge=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop({challenge:fresh})},challenged);
   const usedTwice=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop({challenge:fromEndpoint})},challenged);
   const madeUp=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop({challenge:'made-up-challenge'})},challenged);
   const expiring=(await start(challenged,'attestation-challenge',{})).body.attestation_challenge;await h.advance(301);
   const late=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop({challenge:expiring})},challenged);
   check('A PoP with a challenge from the endpoint or from the error authenticates; a challenge used before, one the server never issued and one older than five minutes are each answered with use_attestation_challenge and a new challenge',withEndpointChallenge.status===200&&withErrorChallenge.status===200&&[usedTwice,madeUp,late].every(r=>r.status===400&&r.body.error==='use_attestation_challenge'&&typeof r.headers['OAuth-Client-Attestation-Challenge']==='string'),JSON.stringify([withEndpointChallenge.body,withErrorChallenge.body,usedTwice.body,madeUp.body,late.body]));
   const revocation=await start(challenged,'revoke',{client_id:attested.client_id,authMethod:null,token:'anything',clientAttestation:attestation(attested),clientAttestationPoP:pop()});
   check('The revocation endpoint asks for a challenge the same way',revocation.status===400&&revocation.body.error==='use_attestation_challenge'&&typeof revocation.headers['OAuth-Client-Attestation-Challenge']==='string',JSON.stringify(revocation));
   const withNonces={...trusted,dpopNonce:true},noncedChallenge=await start(withNonces,'attestation-challenge',{});
   const combinedClient=await register(trusted,{client_name:'Ledger combined',grant_types:['client_credentials'],token_endpoint_auth_method:'attest_jwt_client_auth_dpop',dpop_bound_access_tokens:true,scope:'mcp:read'});
   const proofWithNonce=await credentials(combinedClient,{client_id:combinedClient.client_id,clientAttestation:attestation(combinedClient),dpop:dpopProof(instance,{nonce:noncedChallenge.headers['DPoP-Nonce']})},withNonces);
   check('Where DPoP nonces are required the challenge endpoint also answers a fresh DPoP-Nonce, which the token endpoint accepts in the combined mode\'s proof',typeof noncedChallenge.headers['DPoP-Nonce']==='string'&&proofWithNonce.status===200&&proofWithNonce.body.token_type==='DPoP',JSON.stringify([noncedChallenge.headers,proofWithNonce.body]));
   // case: client-attestation-12-combined
   const combined=await credentials(combinedClient,{client_id:combinedClient.client_id,clientAttestation:attestation(combinedClient),dpop:dpopProof(instance)});
   check('A client registered for attest_jwt_client_auth_dpop authenticates with its attestation and a DPoP proof by the instance key alone, and gets an access token bound to that key',combined.status===200&&combined.body.token_type==='DPoP'&&decode(combined.body.access_token).claims.cnf?.jkt===thumbprint(instance),JSON.stringify(combined.body));
   const combinedFailures=[await credentials(combinedClient,{client_id:combinedClient.client_id,clientAttestation:attestation(combinedClient),dpop:dpopProof(otherInstance)}),await credentials(combinedClient,{client_id:combinedClient.client_id,clientAttestation:attestation(combinedClient),clientAttestationPoP:pop()}),await credentials(combinedClient,{client_id:combinedClient.client_id,clientAttestation:attestation(combinedClient)})];
   const invalidProof=await credentials(combinedClient,{client_id:combinedClient.client_id,clientAttestation:attestation(combinedClient),dpop:dpopProof(instance,{htu:'https://elsewhere.example/token'})});
   check('In combined mode a DPoP proof by another key, a PoP header in its place or no proof at all is invalid_client, and a DPoP proof that fails RFC 9449\'s checks is invalid_dpop_proof',combinedFailures.every(r=>r.body.error==='invalid_client')&&invalidProof.body.error==='invalid_dpop_proof',JSON.stringify([combinedFailures.map(r=>r.body),invalidProof.body]));
   const notCombined=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),dpop:dpopProof(instance)});
   const both=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop(),dpop:dpopProof(otherInstance)});
   check('A client registered for the PoP JWT method cannot use a DPoP proof in place of it; with both, the PoP JWT proves possession and the DPoP proof stands on its own, its key free to differ',notCombined.body.error==='invalid_client'&&both.status===200,JSON.stringify([notCombined.body,both.body]));
   // case: client-attestation-12-refresh
   const app=await register(trusted,{client_name:'Ledger desktop',application_type:'native',redirect_uris:['http://127.0.0.1/callback'],token_endpoint_auth_method:'attest_jwt_client_auth',grant_types:['authorization_code','refresh_token'],scope:'mcp:read'});
   const verifier=a.random()+a.random(),code=await authorize(trusted,app,{code_challenge:hash(verifier),code_challenge_method:'S256'});
   const tokens=await start(trusted,'token',{grant_type:'authorization_code',code,code_verifier:verifier,redirect_uri:app.redirect_uris[0],client_id:app.client_id,authMethod:null,clientAttestation:attestation(app),clientAttestationPoP:pop()});
   const refreshRecord=tokens.status===200?[...a.records].map(([k,r])=>[JSON.parse(k),r]).find(([[namespace,key]])=>namespace==='refresh'&&key===hash(tokens.body.refresh_token)):null;
   const refresh=extra=>start(trusted,'token',{grant_type:'refresh_token',refresh_token:tokens.body.refresh_token,client_id:app.client_id,authMethod:null,...extra});
   const otherKeyRefresh=await refresh({clientAttestation:attestation(app,{key:otherInstance}),clientAttestationPoP:pop({by:otherInstance})});
   const sameKeyRefresh=await refresh({clientAttestation:attestation(app),clientAttestationPoP:pop()});
   check('A refresh token issued to an attested Client Instance is bound to its instance key: an attestation of another instance key cannot refresh it, one of the same key can',tokens.status===200&&refreshRecord?.[1].value.instance_jkt===thumbprint(instance)&&otherKeyRefresh.body.error==='invalid_grant'&&sameKeyRefresh.status===200,JSON.stringify([tokens.body,otherKeyRefresh.body,sameKeyRefresh.body]));
   // case: client-attestation-12-signal
   check('A deployment that trusts attesters signals the proof methods it accepts beside none, so a client may omit the attestation; one that trusts none does not signal',JSON.stringify(metadata.client_attestation_pop_methods_supported)==='["attestation_pop_jwt","dpop_combined","none"]'&&providerMetadata(complete).client_attestation_pop_methods_supported===undefined,JSON.stringify(metadata.client_attestation_pop_methods_supported));
   const signalClient=await register(trusted,{client_name:'Ledger web',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const omitted=await credentials(signalClient,auth(signalClient)),signalled=await credentials(signalClient,{...auth(signalClient),clientAttestation:attestation(signalClient),clientAttestationPoP:pop()}),signalledCombined=await credentials(signalClient,{...auth(signalClient),clientAttestation:attestation(signalClient),dpop:dpopProof(instance)}),badSignal=await credentials(signalClient,{...auth(signalClient),clientAttestation:attestation(signalClient),clientAttestationPoP:pop({by:otherInstance})});
   check('As an additional signal beside a client secret, the attestation may be omitted; when sent, its proof is one of the accepted methods (a PoP JWT or a combined DPoP proof) and is verified',omitted.status===200&&signalled.status===200&&signalledCombined.status===200&&badSignal.body.error==='invalid_client',JSON.stringify([omitted.body,signalled.body,signalledCombined.body,badSignal.body]));
   // case: client-attestation-12-resource
   const atResource={...trusted,attestationChallenge:true};
   const resourceToken=(await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:pop()})).body.access_token;
   const resourcePop=(claims={})=>pop({aud:trusted.resource,...claims});
   const atRS=(extra,cfg=atResource)=>call(cfg,{bearer:resourceToken,...extra});
   const challengeOf=r=>r.headers?.['OAuth-Client-Attestation-Challenge'];
   const noRsChallenge=await atRS({clientAttestation:attestation(attested),clientAttestationPoP:resourcePop()});
   check('A resource that requires a challenge answers a PoP without one with 401, use_attestation_challenge in WWW-Authenticate and a fresh challenge in OAuth-Client-Attestation-Challenge',noRsChallenge.status===401&&/error="use_attestation_challenge"/.test(noRsChallenge.headers['WWW-Authenticate'])&&typeof challengeOf(noRsChallenge)==='string'&&challengeOf(noRsChallenge).length>=32,JSON.stringify(noRsChallenge));
   const rsChallenge=challengeOf(noRsChallenge),withRsChallenge=await atRS({clientAttestation:attestation(attested),clientAttestationPoP:resourcePop({challenge:rsChallenge})});
   check('With that challenge in a PoP for the resource\'s identifier the request is let in',withRsChallenge.status===200,JSON.stringify(withRsChallenge));
   const refusedRs=[await atRS({clientAttestation:attestation(attested),clientAttestationPoP:resourcePop({challenge:rsChallenge})}),await atRS({clientAttestation:attestation(attested),clientAttestationPoP:resourcePop({challenge:'made-up-challenge'})})];
   check('A challenge used before, or one the server never gave, is rejected the same way: 401, use_attestation_challenge and a new challenge',refusedRs.every(r=>r.status===401&&/error="use_attestation_challenge"/.test(r.headers['WWW-Authenticate'])&&typeof challengeOf(r)==='string'&&challengeOf(r)!==rsChallenge),JSON.stringify(refusedRs.map(r=>[r.status,r.headers])));
   const required=await atRS({},{...trusted,resourceAttestation:true});
   check('A resource that requires attestations asks a request without one for it the same way',required.status===401&&/error="use_attestation_challenge"/.test(required.headers['WWW-Authenticate'])&&typeof challengeOf(required)==='string',JSON.stringify(required));
   const rsBad=[await atRS({clientAttestation:attestation(attested),clientAttestationPoP:pop()},trusted),await atRS({clientAttestation:attestation(other),clientAttestationPoP:pop({aud:trusted.resource})},trusted),await atRS({clientAttestation:attestation(attested),clientAttestationPoP:pop({aud:trusted.resource,by:otherInstance})},trusted)];
   const rsGood=await atRS({clientAttestation:attestation(attested),clientAttestationPoP:pop({aud:trusted.resource})},trusted);
   check('Without a challenge requirement a valid attestation is let in; a PoP for the authorization server instead of the resource, an attestation of another client than the token\'s, or a PoP by another key is 401 invalid_client_attestation',rsGood.status===200&&rsBad.every(r=>r.status===401&&/error="invalid_client_attestation"/.test(r.headers['WWW-Authenticate'])),JSON.stringify([rsGood.status,rsBad.map(r=>r.headers['WWW-Authenticate'])]));
   const strictRs=await call(strict,{bearer:'whatever',clientAttestation:'x',clientAttestationPoP:'y'});
   check('A strict profile ignores attestation headers at the resource',strictRs.status===401&&!/attestation/.test(strictRs.headers['WWW-Authenticate']),JSON.stringify(strictRs.headers));
   // case: client-attestation-12-replay
   const replayedPop=pop(),firstPop=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:replayedPop}),secondPop=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:replayedPop});
   const jtiStored=[...a.records].some(([k])=>{const [namespace,key]=JSON.parse(k);return namespace==='client-attestation'||namespace==='client-assertions'&&key===attested.client_id+'\nattestation-pop\n'+decode(replayedPop).claims.jti});
   check('Replay detection by the list of witnessed jti values: the PoP\'s jti is recorded under the client, and the same PoP sent again is refused',firstPop.status===200&&jtiStored&&secondPop.body.error==='invalid_client',JSON.stringify([firstPop.body,secondPop.body]));
   const endpointChallenge=(await start(challenged,'attestation-challenge',{})).body.attestation_challenge;
   const withFresh=pop({challenge:endpointChallenge}),firstChallenged=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:withFresh},challenged),replayChallenged=await credentials(attested,{client_id:attested.client_id,clientAttestation:attestation(attested),clientAttestationPoP:withFresh},challenged);
   check('Replay detection by challenges from the challenge endpoint: a PoP replayed with its challenge is refused, the challenge already used',firstChallenged.status===200&&replayChallenged.status===400&&replayChallenged.body.error==='use_attestation_challenge',JSON.stringify([firstChallenged.body,replayChallenged.body]));
  }

  // ---------------- Seen values in every store (decision 18: accepted deviation from the draft's trie) ----------------
  if(runs('client')){
   // case: client-attestation-12-seen-values
   const fresh=new DeterministicAdapters({seed:'seen-values'}),sqlite=new Adapters({database:':memory:',record:false}),lab=new LabProcessors({world:{now:()=>a.now()},name:'seen-values'});
   const stores=[['deterministic',(event,d)=>fresh.perform('urn:corpo:store',event,d,'seen')],['SQLite',(event,d)=>sqlite.perform('urn:corpo:store',event,d,'seen')],['lab',async(event,d)=>lab.store(event,d)]];
   const results=[];
   try{
    for(const [name,store] of stores){
     const now=a.now(),seen=[['client-assertions','seen-client\nattestation-pop\nabc',now+600],['client-assertions','seen-client\nattestation-pop\nabcd',now+1200],['dpop-proofs','seen-key.abc',now+120],['attestation-challenges','abc',now+300]];
     const inserted=[];for(const [namespace,key,expires] of seen)inserted.push((await store('insert',{namespace,key,value:{expires}}))[1].inserted);
     const again=(await store('insert',{namespace:'client-assertions',key:'seen-client\nattestation-pop\nabc',value:{expires:now+600}}))[1].inserted;
     const prefix=(await store('get',{namespace:'client-assertions',key:'seen-client\nattestation-pop\nab'}))[1].found,otherSpace=(await store('get',{namespace:'dpop-proofs',key:'seen-client\nattestation-pop\nabc'}))[1].found,exact=(await store('get',{namespace:'client-assertions',key:'seen-client\nattestation-pop\nabcd'}))[1].found;
     const early=(await store('collect-budget',{now}))[1].removed;
     const purged=(await store('collect-budget',{now:now+600}))[1].removed;
     const after=await Promise.all(seen.map(async([namespace,key])=>(await store('get',{namespace,key}))[1].found));
     results.push({name,ok:inserted.every(Boolean)&&again===false&&!prefix&&!otherSpace&&exact&&early===0&&purged===3&&JSON.stringify(after)==='[false,true,false,false]',inserted,again,prefix,otherSpace,exact,early,purged,after});
    }
   }finally{sqlite.close();fresh.close()}
   check('In the deterministic, SQLite and lab stores alike a seen value is found by its exact key only (not by a prefix of it, nor in another namespace), a second insert of it fails, and collection deletes exactly the values past their window',results.every(r=>r.ok),JSON.stringify(results));
  }

  // ---------------- RFC 9101: JWT-secured authorization requests ----------------
  if(runs('rfc9101')){
   // case: rfc9101-request-object
   const requestJWK={...clientKey.jwk,kid:'request-key',alg:'RS256',use:'sig'};
   const signedObject=(claims,key=clientKey,header={kid:'request-key'})=>rs256(key,header,claims);
   const jar=await register(complete,{client_name:'Ledger JAR',redirect_uris:['https://ledger.example/callback','https://ledger.example/other'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code'],scope:'mcp:read',jwks:{keys:[requestJWK]},request_object_signing_alg:'RS256'});
   const objectFor=(client,patch={})=>({iss:client.client_id,aud:complete.issuer,client_id:client.client_id,response_type:'code',redirect_uri:client.redirect_uris[0],scope:'mcp:read',state:'inner-state',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',prompt:'consent',...patch});
   // An authorization request carried through to its end: the person signs in
   // and consents where asked; the result is the code or the error the client
   // gets, or the error page (an error found before sign-in goes back to the
   // client after it, authorize.scxml#pendingError).
   const begin=async(query,cfg=complete)=>{
    d.cfg=cfg;const browserBinding=random(),first=await d.start('authorize',{browserBinding,flow:random(),...query});let r=first.response;
    const at=()=>{try{return authorizationURL(r)}catch{return null}};
    if(at()?.origin==='https://accounts.google.com'){const google=at(),code=a.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google});r=await d.input(first.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding})}
    if(r.body?.view==='consent')r=await d.input(first.actor,'consent.submit',{csrf:r.body.csrf,approve:true,browserBinding});
    const location=at();return{status:r.status,body:r.body,location,error:location?location.searchParams.get('error'):r.body?.error,code:location?location.searchParams.get('code'):null};
   };
   const failure=r=>r.error||(r.code?'accepted':String(r.status));
   const refused=r=>!r.code&&['invalid_request_object','invalid_request','invalid_request_uri'].includes(r.error);
   const upstream=r=>!!r.code;
   const onlyObject=await begin({client_id:jar.client_id,request:signedObject(objectFor(jar))});
   check('A request that is not an OpenID request may be a signed Request Object with only client_id beside it: its parameters are the request, and the person is sent to sign in',upstream(onlyObject),JSON.stringify(onlyObject).slice(0,300));
   // Only the object's parameters: the query's state and redirect_uri differ and are ignored.
   const overridden=await begin({client_id:jar.client_id,request:signedObject(objectFor(jar)),state:'outer-state',redirect_uri:jar.redirect_uris[1],scope:'mcp:read mcp:write'});
   const landed=overridden.location;
   check('Only the Request Object\'s parameters are used: a state, scope and redirect_uri the query repeats differently are ignored, and the code goes to the object\'s redirect URI with its state',landed.origin+landed.pathname===jar.redirect_uris[0]&&landed.searchParams.get('state')==='inner-state'&&!!landed.searchParams.get('code'),landed.href);
   const otherClient=await begin({client_id:'another-client',request:signedObject(objectFor(jar))}),mismatch=await begin({client_id:jar.client_id,request:signedObject(objectFor(jar,{client_id:'another-client'}))});
   check('The client_id of the query and of the Request Object must be identical; otherwise the request is refused',!upstream(otherClient)&&!upstream(mismatch)&&refused(mismatch),JSON.stringify([failure(otherClient),failure(mismatch)]));
   const nested=[await begin({client_id:jar.client_id,request:signedObject(objectFor(jar,{request:'x'}))}),await begin({client_id:jar.client_id,request:signedObject(objectFor(jar,{request_uri:'https://ledger.example/r'}))})];
   check('A Request Object that holds request or request_uri is invalid_request_object',nested.every(refused),JSON.stringify(nested.map(failure)));
   const unsignedJar=await register(complete,{client_name:'Ledger unsigned',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code'],scope:'mcp:read',request_object_signing_alg:'none'});
   const forged=[await begin({client_id:unsignedJar.client_id,request:unsecured({},objectFor(unsignedJar))}),await begin({client_id:jar.client_id,request:signedObject(objectFor(jar),stranger)}),await begin({client_id:jar.client_id,request:signedObject(objectFor(jar),clientKey,{kid:'another-key'})}),await begin({client_id:jar.client_id,request:hs256('shared',{kid:'request-key'},objectFor(jar))})];
   check('Under RFC 9101\'s rules a Request Object is signed: an unsigned one, one signed by a key that is not the client\'s, one whose kid names another key and one with a MAC are invalid_request_object',forged.every(refused),JSON.stringify(forged.map(failure)));
   const providerPublic=publicPart(await rsaPrivateJWK(unsafeFixtureKeys.encryption));
   const sealed=await encrypt({alg:'RSA-OAEP-256',enc:'A256GCM',jwk:providerPublic,kid:'corpo-enc-1',cty:'JWT'},signedObject(objectFor(jar)));
   const sealedUnsigned=await encrypt({alg:'RSA-OAEP-256',enc:'A256GCM',jwk:providerPublic,kid:'corpo-enc-1',cty:'JWT'},unsecured({},objectFor(jar)));
   const parts=sealed.split('.');parts[3]=(parts[3][0]==='A'?'B':'A')+parts[3].slice(1);
   const nestedResults=[await begin({client_id:jar.client_id,request:sealed}),await begin({client_id:jar.client_id,request:sealedUnsigned}),await begin({client_id:jar.client_id,request:parts.join('.')})];
   check('An encrypted Request Object is decrypted and must hold a signed one (signed, then encrypted); one that holds an unsigned object, or does not decrypt, is invalid_request_object',upstream(nestedResults[0])&&refused(nestedResults[1])&&refused(nestedResults[2]),JSON.stringify(nestedResults.map(failure)));
   const requiring=await register(complete,{client_name:'Ledger strict RP',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code'],scope:'openid mcp:read',jwks:{keys:[requestJWK]},request_object_signing_alg:'RS256',require_signed_request_object:true});
   const plainOpenID={client_id:requiring.client_id,redirect_uri:requiring.redirect_uris[0],response_type:'code',scope:'openid mcp:read',state:'s',nonce:'n',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256'};
   const withoutObject=await begin(plainOpenID),withObject=await begin({client_id:requiring.client_id,response_type:'code',scope:'openid mcp:read',request:signedObject(objectFor(requiring,{scope:'openid mcp:read',nonce:'n'}))});
   check('A client registered with require_signed_request_object has an authorization request without a signed Request Object refused, even an OpenID one, and one with it accepted',requiring.require_signed_request_object===true&&!upstream(withoutObject)&&failure(withoutObject)==='invalid_request'&&upstream(withObject),JSON.stringify([failure(withoutObject),failure(withObject)]));
   const deployment={...complete,requireSignedRequestObject:true};
   const anyClient=await begin({client_id:unsignedJar.client_id,redirect_uri:unsignedJar.redirect_uris[0],response_type:'code',scope:'mcp:read',state:'s',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256'},deployment);
   check('A deployment that requires signed Request Objects advertises require_signed_request_object and refuses any client\'s request without one; by default the metadata omits it',providerMetadata(deployment).require_signed_request_object===true&&providerMetadata(complete).require_signed_request_object===undefined&&!upstream(anyClient),JSON.stringify(failure(anyClient)));
   const oidcClient=await register(complete,{client_name:'Ledger RP',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code'],scope:'openid mcp:read',request_object_signing_alg:'none'});
   const merged=await begin({client_id:oidcClient.client_id,redirect_uri:oidcClient.redirect_uris[0],response_type:'code',scope:'openid mcp:read',state:'s',nonce:'n',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',request:unsecured({},{client_id:oidcClient.client_id,response_type:'code',scope:'openid mcp:read'})});
   const strictProfile=await begin({client_id:jar.client_id,request:signedObject(objectFor(jar))},config(undefined,undefined,'oidc-dynamic'));
   check('An OpenID request of a client that requires nothing keeps OpenID Connect\'s rules (an unsigned object, query parameters beside it); a profile without the feature takes no Request Object outside OpenID requests',upstream(merged)&&!upstream(strictProfile),JSON.stringify([failure(merged),failure(strictProfile)]));
   // case: rfc9101-fetch
   const cert=(names,cn='ledger.example')=>({subject:{CN:cn},subjectaltname:names});
   const identities=[dnsIdentity('ledger.example',cert('DNS:ledger.example')),dnsIdentity('a.ledger.example',cert('DNS:*.ledger.example')),dnsIdentity('ledger.example',cert(undefined)),dnsIdentity('ledger.example',cert('URI:https://ledger.example/')),dnsIdentity('ledger.example',cert('DNS:other.example','ledger.example')),dnsIdentity('a.b.ledger.example',cert('DNS:*.ledger.example'))];
   check('The fetcher of Request Objects identifies the server by a DNS-ID only: a matching dNSName or wildcard is accepted; a certificate named only in its Common Name or a URI-ID, another name, or a wildcard over two labels is refused',identities[0]===undefined&&identities[1]===undefined&&identities.slice(2).every(e=>e instanceof Error),JSON.stringify(identities.map(e=>e?.message||'ok')));
   let dialed=null;const fakeDial=(url,options)=>{dialed={url:url.href,options};throw Error('no network in this test')};
   await fetchDocument('https://ledger.example/request/1',{representation:'request-object',resolve:async()=>[{address:'93.184.216.34',family:4}],dial:fakeDial,forceRefresh:true});
   const plainHttp=await fetchDocument('http://ledger.example/request/1',{representation:'request-object',resolve:async()=>[{address:'93.184.216.34',family:4}],dial:fakeDial,forceRefresh:true});
   check('It fetches with GET over TLS 1.2 or later, validating the certificate chain and checking the DNS-ID; an http URI is refused without a connection',dialed?.options.method==='GET'&&dialed.options.minVersion==='TLSv1.2'&&dialed.options.rejectUnauthorized===true&&dialed.options.checkServerIdentity===dnsIdentity&&plainHttp.status===400,JSON.stringify(dialed?.options&&{...dialed.options,signal:undefined,checkServerIdentity:String(dialed.options.checkServerIdentity===dnsIdentity)}));
  }

  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' ledger checks passed');
 }finally{await h.close();a.close()}
}
if(!only){
 const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
 writeFileSync('evidence/ledger.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n');
}
