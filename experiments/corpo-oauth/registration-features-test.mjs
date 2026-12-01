// The optional registration features (registration stream): JWT client
// authentication, the client configuration endpoint, software statements,
// language-tagged metadata, encryption and signing preferences, sector
// identifiers, initial access tokens, separate registrations, and their client ID
// metadata document counterparts. Each runs on the complete profile and, where
// it is optional, is absent from a strict one. Deterministic processors,
// embedded TinyActors. `node registration-features-test.mjs --declare` rewrites
// the scenario declarations from the checks (only when adding checks).
import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {createPrivateKey,createPublicKey,sign,constants} from 'node:crypto';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash,NOW,b64} from './testing/deterministic-adapters.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {macSign} from './protocol/jose-encryption.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {profiles as compatibilityCatalog} from './protocol/compatibility.generated.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/registration-features.xml',declare=process.argv.includes('--declare');
const claimsOf={
 'jwt-client-authentication':['rfc8414-b0070','rfc8414-b0074','rfc8414-b0077','cimd-00-b0040','cimd-00-b0041','cimd-03-b0060','cimd-03-b0062','oidc-registration-b0064','oidc-registration-b0222','rfc8725-b0078'],
 'client-secret-jwt':['oidc-registration-b0064','oidc-registration-b0222','rfc8725-b0078'],
 'client-configuration':['oidc-registration-b0083','oidc-registration-b0088','oidc-registration-b0108','oidc-registration-b0110','oidc-registration-b0111','oidc-registration-b0112','oidc-registration-b0113','oidc-registration-b0115','oidc-registration-b0117','oidc-registration-b0119','oidc-registration-b0120'],
 'software-statements':['rfc7591-b0152','rfc7591-b0172','rfc7591-b0224','rfc7591-b0251','rfc7591-b0376','rfc7591-b0378','rfc7591-b0183','oidc-registration-b0072'],
 'localized-metadata':['rfc7591-b0163','rfc7591-b0164','rfc7591-b0168','oidc-registration-b0073'],
 'encryption-preferences':['oidc-registration-b0055','oidc-registration-b0056','oidc-registration-b0058','oidc-registration-b0059','oidc-registration-b0061','oidc-registration-b0062','oidc-registration-b0174','oidc-registration-b0180','oidc-registration-b0186','oidc-registration-b0192','oidc-registration-b0198'],
 'sector-identifier':['oidc-registration-b0052','oidc-registration-b0124'],
 'initial-access-token':['rfc7591-b0190'],
 'separate-registration':['rfc7591-b0365','rfc7591-b0369'],
 'registration-names':['rfc7591-b0299','rfc7591-b0349','oidc-registration-b0100','oidc-registration-b0068'],
 'cimd-confidential':['cimd-00-b0042','cimd-03-b0028','cimd-03-b0060','cimd-03-b0062','cimd-03-b0039'],
 'cimd-trust-revocation':['cimd-00-b0044','cimd-03-b0082'],
 'cimd-service-methods':['cimd-03-b0051','cimd-03-b0061'],
 'logo-display':['cimd-03-b0120','cimd-03-b0121'],
 'assertion-audience':['oauth21-17-b0148'],
 'assertion-compatibility':['oauth21-17-b0148'],
 'assertion-audience-strict':['oauth21-17-b0148'],
};
let cases=[];
if(!declare){execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));}
const fingerprint=declare?'':execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const keyPair=name=>{const privateKey=createPrivateKey(unsafeFixtureKeys[name]);return{privateKey,jwk:createPublicKey(privateKey).export({format:'jwk'})}};
const clientKey=keyPair('google'),otherKey=keyPair('rotation'),publisherKey=keyPair('self-issued');
const rs256=(key,header,claims)=>{const message=b64(JSON.stringify({alg:'RS256',...header}))+'.'+b64(JSON.stringify(claims));return message+'.'+sign('RSA-SHA256',Buffer.from(message),{key,padding:constants.RSA_PKCS1_PADDING}).toString('base64url')};
const assertionType='urn:ietf:params:oauth:client-assertion-type:jwt-bearer';
const publisher='https://publisher.example';
for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'registration-features/'+engine}),h=new Type(a),d=new Scenario(h,a),checks=[];
 const check=(id,name,condition)=>{assert.ok(condition,engine+': '+id+': '+name);checks.push({id,name})};
 const complete={...config(undefined,undefined,'complete'),softwareStatementIssuers:[{iss:publisher,jwks:{keys:[{...publisherKey.jwk,kid:'publisher-1',use:'sig'}]},singleInstance:true}]};
 const without=feature=>({...complete,features:{...complete.features,optional:complete.features.optional.filter(f=>f!==feature)}});
 const strict=config(undefined,undefined,'oauth21'),dynamic=config(undefined,undefined,'oidc-dynamic');
 const start=async(chart,req,cfg=complete)=>{d.cfg=cfg;return(await d.start(chart,req)).response};
 const register=(metadata,cfg=complete)=>start('register',metadata,cfg);
 const assertion=(client,patch={},header={})=>rs256(clientKey.privateKey,{typ:'client-authentication+jwt',kid:'client-key',...header},{iss:client.client_id,sub:client.client_id,aud:complete.issuer,exp:NOW+300,iat:NOW,jti:'jti-'+a.random(),...patch});
 const token=(form,cfg=complete)=>start('token',{grant_type:'client_credentials',authMethod:null,...form},cfg);
 const invalidClient=r=>r.status===400&&r.body?.error==='invalid_client';
 const record=id=>a.records.get(JSON.stringify(['clients',id]));
 try{
  // ---- private_key_jwt (RFC 7523, OIDC Core 9, CIMD 03 4) ----
  const keyClient=(await register({client_name:'Nightly export',grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_signing_alg:'RS256',jwks:{keys:[{...clientKey.jwk,kid:'client-key',use:'sig'}]},scope:'mcp:read'})).body;
  check('jwt-client-authentication','A client registers for private_key_jwt with its public keys and gets no secret',keyClient.client_id&&keyClient.token_endpoint_auth_method==='private_key_jwt'&&keyClient.client_secret===undefined&&keyClient.token_endpoint_auth_signing_alg==='RS256');
  const jti='jti-replayed',good=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient,{jti})});
  check('jwt-client-authentication','A token request authenticated with a signed client assertion is answered',good.status===200&&typeof good.body.access_token==='string');
  const replay=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient,{jti})});
  check('jwt-client-authentication','An assertion whose jti was used is refused with invalid_client',invalidClient(replay));
  const noSubjectId=await token({client_assertion_type:assertionType,client_assertion:assertion(keyClient)});
  check('jwt-client-authentication','The assertion subject identifies the client when client_id is omitted',noSubjectId.status===200);
  const bare=await token({client_id:keyClient.client_id});
  check('jwt-client-authentication','A confidential private_key_jwt client that does not authenticate is refused',invalidClient(bare));
  const confused=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient,{},{typ:'at+jwt'})});
  check('jwt-client-authentication','An assertion of another JWT type is refused (explicit typing)',invalidClient(confused));
  const forged=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:rs256(otherKey.privateKey,{typ:'client-authentication+jwt',kid:'client-key'},{iss:keyClient.client_id,sub:keyClient.client_id,aud:complete.issuer,exp:NOW+300,jti:'forged'})});
  check('jwt-client-authentication','An assertion signed by a key the client did not register is refused',invalidClient(forged));
  const wrongAudience=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient,{aud:'https://elsewhere.example/token'})});
  const expired=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient,{exp:NOW-1})});
  check('jwt-client-authentication','An assertion for another audience or past its expiry is refused',invalidClient(wrongAudience)&&invalidClient(expired));
  const mac=await macSign('a-guessable-password',{typ:'client-authentication+jwt'},{iss:keyClient.client_id,sub:keyClient.client_id,aud:complete.issuer,exp:NOW+300,jti:'hs'});
  const algorithmSwap=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:mac});
  check('jwt-client-authentication','An assertion with an algorithm other than the registered one is refused (algorithm allowlist)',invalidClient(algorithmSwap));
  const mixed=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient),client_secret:'also'});
  check('jwt-client-authentication','An assertion combined with a secret is refused',invalidClient(mixed));
  a.documents.set('https://jobs.example/jwks.json',{status:200,body:{keys:[{...clientKey.jwk,kid:'client-key',use:'sig'}]}});
  const uriClient=(await register({client_name:'Published keys',grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',jwks_uri:'https://jobs.example/jwks.json'})).body;
  const viaURI=await token({client_id:uriClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(uriClient)});
  check('jwt-client-authentication','The verification key is discovered from the client\'s jwks_uri',viaURI.status===200);
  const revoked=await start('revoke',{token:good.body.access_token,client_id:keyClient.client_id,authMethod:null,client_assertion_type:assertionType,client_assertion:assertion(keyClient)});
  check('jwt-client-authentication','The revocation endpoint accepts the same client authentication',revoked.status===200);
  const fresh=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient)});
  const introspected=await start('introspect',{token:fresh.body.access_token,client_id:keyClient.client_id,authMethod:null,client_assertion_type:assertionType,client_assertion:assertion(keyClient)},{...complete,introspectionClientIds:[keyClient.client_id]});
  check('jwt-client-authentication','The introspection endpoint accepts the same client authentication',introspected.status===200&&introspected.body.active===true);
  const keyless=await register({grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt'});
  check('jwt-client-authentication','private_key_jwt without jwks or jwks_uri cannot register',keyless.status===400&&keyless.body.error==='invalid_client_metadata');
  const unsigned=await register({grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_signing_alg:'none',jwks:{keys:[clientKey.jwk]}});
  check('jwt-client-authentication','token_endpoint_auth_signing_alg none is refused',unsigned.status===400);
  const strictKey=await register({redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'private_key_jwt',jwks:{keys:[clientKey.jwk]}},strict);
  check('jwt-client-authentication','A profile without the feature refuses private_key_jwt registrations',strictKey.status===400&&strictKey.body.error==='invalid_client_metadata');

  // ---- the assertion audience (rfc7523bis 3.1, OAuth 2.1 2.4.2) and its legacy override ----
  const withAudience=(client,aud,cfg=complete)=>token({client_id:client.client_id,client_assertion_type:assertionType,client_assertion:assertion(client,{aud})},cfg);
  const issuerOnly=await withAudience(keyClient,complete.issuer);
  check('assertion-audience','An assertion whose aud is the issuer identifier, a single string, authenticates the client',issuerOnly.status===200);
  const tokenEndpointAudience=await withAudience(keyClient,complete.issuer+'/token');
  check('assertion-audience','The token endpoint URL as aud is refused',invalidClient(tokenEndpointAudience));
  const arrays=[await withAudience(keyClient,[complete.issuer]),await withAudience(keyClient,[complete.issuer,'https://other.example']),await withAudience(keyClient,'https://other.example')];
  check('assertion-audience','An array, even one holding only the issuer, or any other value is refused',arrays.every(invalidClient));
  const legacyClient=(await register({client_name:'Core 9 job',grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',jwks:{keys:[{...clientKey.jwk,kid:'client-key',use:'sig'}]},scope:'mcp:read'})).body;
  const legacyProfile={...compatibilityCatalog.find(p=>p.id==='legacy-assertion-audience'),enabled:true,selector:legacyClient.client_id};
  const legacyCfg={...complete,compatibilityProfiles:[legacyProfile]},auditBefore=a.audit.length;
  const legacyTokenEndpoint=await withAudience(legacyClient,complete.issuer+'/token',legacyCfg),legacyArray=await withAudience(legacyClient,[complete.issuer,'https://other.example'],legacyCfg);
  check('assertion-compatibility','The client a compatibility profile names keeps the OpenID Connect Core 9 audiences, and the application is audited',legacyTokenEndpoint.status===200&&legacyArray.status===200&&a.audit.slice(auditBefore).some(e=>e.profile==='legacy-assertion-audience'&&e.peer===legacyClient.client_id&&e.phase==='token'));
  const legacyStillStrict=await token({client_id:legacyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(legacyClient,{aud:complete.issuer+'/token',exp:NOW-1})},legacyCfg);
  check('assertion-compatibility','The override changes the audience only: an expired assertion from that client is still refused',invalidClient(legacyStillStrict));
  const otherUnderProfile=await withAudience(keyClient,complete.issuer+'/token',legacyCfg);
  check('assertion-compatibility','Any other client under the same configuration is held to the issuer-only audience',invalidClient(otherUnderProfile));
  const expiredProfile=await withAudience(legacyClient,complete.issuer+'/token',{...complete,compatibilityProfiles:[{...legacyProfile,expires:'2026-01-01'}]}),disabledProfile=await withAudience(legacyClient,complete.issuer+'/token',{...complete,compatibilityProfiles:[{...legacyProfile,enabled:false}]});
  check('assertion-compatibility','An expired or disabled override applies to nobody',invalidClient(expiredProfile)&&invalidClient(disabledProfile));
  const core9={...complete,features:{...complete.features,optional:complete.features.optional.filter(f=>f!=='assertion-audience-issuer-only')}};
  const core9Endpoint=await withAudience(keyClient,complete.issuer+'/token',core9),core9Array=await withAudience(keyClient,[complete.issuer,'https://other.example'],core9),core9Other=await withAudience(keyClient,'https://other.example',core9);
  check('assertion-audience-strict','A profile without the issuer-only rule keeps the OpenID Connect Core 9 audiences, and refuses others',core9Endpoint.status===200&&core9Array.status===200&&invalidClient(core9Other));
  const strictAssertion=await token({client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion(keyClient)},strict);
  check('assertion-audience-strict','A strict profile without JWT client authentication accepts no client assertion at all',invalidClient(strictAssertion));

  // ---- client_secret_jwt ----
  const secretClient=(await register({client_name:'Secret assertions',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_jwt'})).body;
  check('client-secret-jwt','A client_secret_jwt client gets a server-generated secret of at least 256 bits',typeof secretClient.client_secret==='string'&&Buffer.from(secretClient.client_secret,'base64url').length>=32&&secretClient.client_secret_key===undefined);
  const hmac=(secret,patch={})=>macSign(secret,{typ:'client-authentication+jwt'},{iss:secretClient.client_id,sub:secretClient.client_id,aud:complete.issuer,exp:NOW+300,jti:'hs-'+a.random(),...patch});
  const macGood=await token({client_id:secretClient.client_id,client_assertion_type:assertionType,client_assertion:await hmac(secretClient.client_secret)});
  check('client-secret-jwt','An HS256 assertion keyed with the client secret authenticates the client',macGood.status===200);
  const macBad=await token({client_id:secretClient.client_id,client_assertion_type:assertionType,client_assertion:await hmac('password1')});
  check('client-secret-jwt','An HS256 assertion keyed with a guessed password is refused',invalidClient(macBad));
  const plainSecret=await token({client_id:secretClient.client_id,authMethod:'client_secret_post',client_secret:secretClient.client_secret});
  check('client-secret-jwt','The secret itself is not accepted in place of the registered JWT method',invalidClient(plainSecret));

  // ---- client configuration endpoint (OIDC Registration 4) ----
  const managed=await register({client_name:'Managed app',redirect_uris:['https://managed.example/cb'],token_endpoint_auth_method:'client_secret_basic'});
  const mb=managed.body;
  check('client-configuration','Registration returns a registration access token and the fully qualified client configuration URL',managed.status===201&&typeof mb.registration_access_token==='string'&&mb.registration_client_uri===complete.issuer+'/register/'+encodeURIComponent(mb.client_id));
  const stored=record(mb.client_id);
  check('client-configuration','The server keeps only the digest of the registration access token',stored.value.registration_access_token_hash===hash(mb.registration_access_token)&&!JSON.stringify(stored.value).includes(mb.registration_access_token));
  const read=await start('client-configuration',{client_id:mb.client_id,bearer:mb.registration_access_token});
  check('client-configuration','A read with the token answers 200 JSON with every registered member at the top level',read.status===200&&read.headers['Cache-Control']==='no-store'&&read.body.client_id===mb.client_id&&read.body.client_name==='Managed app'&&JSON.stringify(read.body.redirect_uris)==='["https://managed.example/cb"]'&&read.body.client_id_issued_at===mb.client_id_issued_at&&read.body.registration_client_uri===mb.registration_client_uri&&read.body.client_secret_hash===undefined&&read.body.registration_access_token_hash===undefined);
  const versionBefore=record(mb.client_id).version,again=await start('client-configuration',{client_id:mb.client_id,bearer:mb.registration_access_token});
  check('client-configuration','A read changes nothing: a second read is the same and the record keeps its version',JSON.stringify(again.body)===JSON.stringify(read.body)&&record(mb.client_id).version===versionBefore);
  const otherClient=(await register({redirect_uris:['https://other.example/cb']})).body;
  const crossed=await start('client-configuration',{client_id:otherClient.client_id,bearer:mb.registration_access_token});
  check('client-configuration','A token issued to another client is refused for this one with 401 invalid_token',crossed.status===401&&/error="invalid_token"/.test(crossed.headers['WWW-Authenticate']));
  const unknown=await start('client-configuration',{client_id:'client_does-not-exist',bearer:mb.registration_access_token});
  check('client-configuration','An unknown client is 401, never 404',unknown.status===401);
  const anonymous=await start('client-configuration',{client_id:mb.client_id,bearer:''});
  check('client-configuration','A read without a token is a bearer challenge without an error code',anonymous.status===401&&/^Bearer /.test(anonymous.headers['WWW-Authenticate'])&&!/error=/.test(anonymous.headers['WWW-Authenticate']));
  stored.value.configuration_read=false;
  const locked=await start('client-configuration',{client_id:mb.client_id,bearer:mb.registration_access_token});
  check('client-configuration','A client whose record an operator locked gets 403 with its valid token',locked.status===403);
  const strictManaged=(await register({redirect_uris:['https://managed.example/cb']},strict)).body;
  const strictRead=await start('client-configuration',{client_id:strictManaged.client_id,bearer:'anything'},strict);
  check('client-configuration','Without the feature registration returns no token and the endpoint is not provisioned',strictManaged.registration_access_token===undefined&&strictManaged.registration_client_uri===undefined&&strictRead.status===404);

  // ---- software statements (RFC 7591 2.3) ----
  const statementClaims={iss:publisher,software_id:'4NRB1-0XZABZI9E6-5SM3R',software_version:'2.1',client_name:'Signed name',redirect_uris:['https://signed.example/cb'],token_endpoint_auth_method:'none'};
  const statement=rs256(publisherKey.privateKey,{kid:'publisher-1'},statementClaims);
  const signed=await register({software_statement:statement,client_name:'Tampered name',redirect_uris:['https://signed.example/cb'],token_endpoint_auth_method:'none'});
  check('software-statements','A trusted statement\'s metadata take precedence over the plain JSON members',signed.status===201&&signed.body.client_name==='Signed name');
  check('software-statements','The response returns the statement unmodified and the metadata used from it at the top level',signed.body.software_statement===statement&&signed.body.software_id==='4NRB1-0XZABZI9E6-5SM3R'&&signed.body.software_version==='2.1');
  const duplicate=await register({software_statement:statement});
  check('software-statements','A second registration of single-instance software with the same software_id and version is refused',duplicate.status===400&&duplicate.body.error==='unapproved_software_statement');
  const untrusted=await register({software_statement:rs256(publisherKey.privateKey,{kid:'publisher-1'},{...statementClaims,iss:'https://unknown-publisher.example'})});
  check('software-statements','A statement from a publisher the server does not trust is unapproved',untrusted.status===400&&untrusted.body.error==='unapproved_software_statement');
  const badSignature=await register({software_statement:rs256(otherKey.privateKey,{kid:'publisher-1'},{...statementClaims,software_id:'x'})});
  const unsecuredStatement=await register({software_statement:b64(JSON.stringify({alg:'none'}))+'.'+b64(JSON.stringify({...statementClaims,software_id:'y'}))+'.'});
  const noIssuer=await register({software_statement:rs256(publisherKey.privateKey,{kid:'publisher-1'},{software_id:'z',redirect_uris:['https://signed.example/cb']})});
  check('software-statements','A statement must be signed by the publisher\'s key and carry an iss',badSignature.body.error==='invalid_software_statement'&&unsecuredStatement.body.error==='invalid_software_statement'&&noIssuer.status===400);
  const jsonOnly=await register({software_id:'json-only',software_version:'1',redirect_uris:['https://plain.example/cb']});
  check('software-statements','software_id and software_version, metadata of another specification, are accepted and returned',jsonOnly.status===201&&jsonOnly.body.software_id==='json-only'&&jsonOnly.body.software_version==='1');
  const strictStatement=await register({software_statement:statement,client_name:'Plain name',redirect_uris:['https://plain.example/cb'],token_endpoint_auth_method:'none'},strict);
  check('software-statements','Without the feature the statement is ignored as unknown metadata',strictStatement.status===201&&strictStatement.body.client_name==='Plain name'&&strictStatement.body.software_statement===undefined);
  const directStatement=rs256(publisherKey.privateKey,{kid:'publisher-1'},{iss:publisher,software_id:'direct',client_name:'Statement client',redirect_uris:['https://direct.example/cb']});
  d.cfg=complete;const direct=await d.start('authorize',{client_id:directStatement,redirect_uri:'https://direct.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'direct-flow',browserBinding:'direct-browser'});
  let consent={};if(direct.response.status===302){const up=authorizationURL(direct.response);const code=a.issueGoogleCode(up.searchParams.get('nonce'),{},up.searchParams.get('code_challenge'),{authorization:up});consent=await d.input(direct.actor,'google.callback',{state:up.searchParams.get('state'),code,browserBinding:'direct-browser'});}
  check('software-statements','A trusted statement is accepted directly as a client identifier without prior registration',consent.body?.view==='consent'&&consent.body.clientName==='Statement client');
  d.cfg=strict;const strictDirect=(await d.start('authorize',{client_id:directStatement,redirect_uri:'https://direct.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'strict-flow',browserBinding:'strict-browser'})).response;
  check('software-statements','Without the feature a statement is no client identifier',strictDirect.status===400);

  // ---- language-tagged metadata (RFC 7591 2.2, OIDC Registration 2.1) ----
  const localized=await register({client_name:'Notes','client_name#fr':'Carnet','client_name#ja-Jpan-JP':'ノート','tos_uri#fr':'https://notes.example/conditions',tos_uri:'https://notes.example/terms',redirect_uris:['https://notes.example/cb'],token_endpoint_auth_method:'none'});
  check('localized-metadata','Members tagged with BCP 47 language tags are kept beside the untagged ones',localized.status===201&&localized.body['client_name#fr']==='Carnet'&&localized.body['client_name#ja-Jpan-JP']==='ノート'&&localized.body['tos_uri#fr']==='https://notes.example/conditions'&&localized.body.client_name==='Notes');
  const badTagged=await register({client_name:'Notes','tos_uri#fr':'http://notes.example/conditions',redirect_uris:['https://notes.example/cb']});
  const wrongType=await register({client_name:'Notes','client_name#fr':7,redirect_uris:['https://notes.example/cb']});
  check('localized-metadata','Tagged values follow the rules of their member: https links, strings',badTagged.status===400&&wrongType.status===400);
  const flow=async(client,locales,id)=>{d.cfg=complete;const r=await d.start('authorize',{client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:id,browserBinding:id,...(locales?{ui_locales:locales}:{})});const up=authorizationURL(r.response);const code=a.issueGoogleCode(up.searchParams.get('nonce'),{},up.searchParams.get('code_challenge'),{authorization:up});return d.input(r.actor,'google.callback',{state:up.searchParams.get('state'),code,browserBinding:id})};
  const french=await flow(localized.body,'fr-CA en','fr-flow'),japanese=await flow(localized.body,'JA-jpan-jp','ja-flow'),plain=await flow(localized.body,'de','de-flow');
  check('localized-metadata','Consent shows the name for the person\'s locales, tags compared case-insensitively and cut down subtag by subtag',french.body.clientName==='Carnet'&&french.body.tosUri==='https://notes.example/conditions'&&french.body.locale==='fr'&&japanese.body.clientName==='ノート');
  check('localized-metadata','Without a match the untagged value is shown as is',plain.body.clientName==='Notes'&&plain.body.tosUri==='https://notes.example/terms'&&plain.body.locale==='en');
  const strictLocalized=await register({client_name:'Notes','client_name#fr':'Carnet',redirect_uris:['https://notes.example/cb']},strict);
  check('localized-metadata','Without the feature tagged members are ignored as unknown metadata',strictLocalized.status===201&&strictLocalized.body['client_name#fr']===undefined);

  // ---- encryption and signing preferences (OIDC Registration 2) ----
  const rp={redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none'};
  const encrypted=await register({...rp,id_token_encrypted_response_alg:'RSA-OAEP-256',userinfo_signed_response_alg:'RS256',userinfo_encrypted_response_alg:'RSA-OAEP-256',userinfo_encrypted_response_enc:'A256GCM',request_object_encryption_alg:'RSA-OAEP-256'});
  check('encryption-preferences','An offered encryption alg without its enc gets A128CBC-HS256',encrypted.status===201&&encrypted.body.id_token_encrypted_response_enc==='A128CBC-HS256'&&encrypted.body.request_object_encryption_enc==='A128CBC-HS256'&&encrypted.body.userinfo_encrypted_response_enc==='A256GCM'&&encrypted.body.userinfo_signed_response_alg==='RS256');
  const encOnly=[await register({...rp,id_token_encrypted_response_enc:'A128CBC-HS256'}),await register({...rp,userinfo_encrypted_response_enc:'A128CBC-HS256'}),await register({...rp,request_object_encryption_enc:'A128CBC-HS256'})];
  check('encryption-preferences','An enc without its alg is refused',encOnly.every(r=>r.status===400&&r.body.error==='invalid_client_metadata'));
  const unoffered=[await register({...rp,id_token_encrypted_response_alg:'RSA1_5'}),await register({...rp,userinfo_signed_response_alg:'HS256'}),await register({...rp,userinfo_encrypted_response_alg:'RSA-OAEP-256',userinfo_encrypted_response_enc:'A192GCM'})];
  check('encryption-preferences','Algorithms the issuer does not offer are refused',unoffered.every(r=>r.status===400));
  const dynamicEncrypted=await register({...rp,id_token_encrypted_response_alg:'RSA-OAEP-256'},dynamic),dynamicSigned=await register({...rp,userinfo_signed_response_alg:'RS256'},dynamic);
  check('encryption-preferences','A profile without the features refuses the preferences',dynamicEncrypted.status===400&&dynamicSigned.status===400);

  // ---- sector identifiers (OIDC Registration 5) ----
  a.documents.set('https://sector.example/redirects.json',{status:200,body:['https://one.example/cb','https://two.example/cb']});
  const sector=await register({redirect_uris:['https://one.example/cb','https://two.example/cb'],subject_type:'pairwise',sector_identifier_uri:'https://sector.example/redirects.json',token_endpoint_auth_method:'none'});
  check('sector-identifier','A sector identifier document holding every redirect URI registers a pairwise client for the sector\'s host',sector.status===201&&sector.body.subject_type==='pairwise'&&record(sector.body.client_id).value.sector_identifier==='sector.example');
  const outside=await register({redirect_uris:['https://one.example/cb','https://three.example/cb'],subject_type:'pairwise',sector_identifier_uri:'https://sector.example/redirects.json'});
  check('sector-identifier','A redirect URI missing from the sector document fails registration',outside.status===400&&outside.body.error==='invalid_client_metadata');
  const insecure=await register({redirect_uris:['https://one.example/cb'],sector_identifier_uri:'http://sector.example/redirects.json'});
  check('sector-identifier','A sector identifier must be an https URL',insecure.status===400);
  const hosts=await register({redirect_uris:['https://one.example/cb','https://two.example/cb'],subject_type:'pairwise'});
  check('sector-identifier','Pairwise redirect URIs on several hosts need a sector identifier',hosts.status===400);
  const dynamicSector=await register({redirect_uris:['https://one.example/cb'],sector_identifier_uri:'https://sector.example/redirects.json'},dynamic);
  check('sector-identifier','A profile without pairwise subjects refuses a sector identifier',dynamicSector.status===400);

  // ---- initial access tokens (RFC 7591 3) ----
  a.records.set(JSON.stringify(['initial-access-tokens',hash('partner-onboarding-token')]),{version:1,value:{expires:NOW+3600}});
  const withToken=await register({...rp,initialAccessToken:'partner-onboarding-token'}),badToken=await register({...rp,initialAccessToken:'guessed-token'}),open=await register(rp);
  check('initial-access-token','A registration with a valid initial access token is accepted; an unknown token is 401 invalid_token',withToken.status===201&&badToken.status===401&&/error="invalid_token"/.test(badToken.headers['WWW-Authenticate']));
  const required={...complete,requireInitialAccessToken:true},closed=await register(rp,required),admitted=await register({...rp,initialAccessToken:'partner-onboarding-token'},required);
  check('initial-access-token','A deployment that requires one admits only previously authorized parties',open.status===201&&closed.status===401&&/^Bearer /.test(closed.headers['WWW-Authenticate'])&&admitted.status===201);
  const strictToken=await register({...rp,initialAccessToken:'guessed-token'},strict);
  check('initial-access-token','Without the feature the endpoint is open and the token is not read',strictToken.status===201);

  // ---- separate registrations (RFC 7591 3.2.2) ----
  const both={grant_types:['authorization_code','client_credentials'],redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'client_secret_basic'};
  const separated=await register(both),together=await register(both,without('separate-grant-registration'));
  check('separate-registration','client_credentials registered together with a user grant is invalid_client_metadata',separated.status===400&&separated.body.error==='invalid_client_metadata');
  check('separate-registration','Without the policy the grants register together',together.status===201);

  // ---- names, error members, login initiation ----
  const cased=await register({redirect_uris:['https://rp.example/cb'],Client_Name:'Shouting',token_endpoint_auth_method:'none'});
  check('registration-names','Metadata names are case sensitive: a name differing only in case is not understood',cased.status===201&&cased.body.client_name!=='Shouting'&&cased.body.Client_Name===undefined);
  const casedMethod=await register({redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'Client_Secret_Basic'});
  check('registration-names','Authentication method names are case sensitive',casedMethod.status===400);
  check('registration-names','An error response may carry other members: an error_uri into the documentation',casedMethod.body.error_uri===complete.issuer+'/docs#invalid_client_metadata');
  const strictError=await register({redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'Client_Secret_Basic'},strict);
  check('registration-names','Without the documentation feature an error is error and description only',strictError.status===400&&strictError.body.error_uri===undefined);
  const initiating=await register({...rp,initiate_login_uri:'https://rp.example/login'}),insecureLogin=await register({...rp,initiate_login_uri:'http://rp.example/login'});
  check('registration-names','initiate_login_uri is an https URI',initiating.status===201&&initiating.body.initiate_login_uri==='https://rp.example/login'&&insecureLogin.status===400);

  // ---- client ID metadata documents ----
  const cimd=(path,body)=>{const url='https://tools.example/'+path;a.documents.set(url,{status:200,body:{client_id:url,client_name:'Tool '+path,redirect_uris:['https://tools.example/cb'],...body}});return url};
  const confidentialURL=cimd('confidential',{token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_methods_supported:['private_key_jwt'],grant_types:['client_credentials'],jwks:{keys:[{...clientKey.jwk,kid:'client-key'}]}});
  const urlClient={client_id:confidentialURL};
  const cimdToken=await token({client_id:confidentialURL,client_assertion_type:assertionType,client_assertion:assertion(urlClient)});
  const cimdBare=await token({client_id:confidentialURL});
  check('cimd-confidential','A metadata document declaring private_key_jwt with its keys makes a confidential client that must authenticate with them',cimdToken.status===200&&invalidClient(cimdBare));
  const keylessURL=cimd('keyless',{token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_methods_supported:['private_key_jwt']});
  d.cfg=complete;const keylessAuthorize=(await d.start('authorize',{client_id:keylessURL,redirect_uri:'https://tools.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'keyless',browserBinding:'keyless'})).response;
  check('cimd-confidential','A private_key_jwt document without jwks or jwks_uri fails the authorization request',keylessAuthorize.status===400&&keylessAuthorize.body.error==='invalid_client'&&!keylessAuthorize.headers.Location);
  const strictURL=cimd('strict-confidential',{token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_methods_supported:['private_key_jwt'],grant_types:['client_credentials'],jwks:{keys:[{...clientKey.jwk,kid:'client-key'}]}});
  const strictCIMD=await token({client_id:strictURL,client_assertion_type:assertionType,client_assertion:assertion({client_id:strictURL})},strict);
  check('cimd-confidential','Without the feature a private_key_jwt document is refused',invalidClient(strictCIMD));
  const profiled={...complete,cimdAuthentication:'private_key_jwt'},publicURL=cimd('public-under-profile',{grant_types:['client_credentials'],token_endpoint_auth_method:'none',token_endpoint_auth_methods_supported:['none']});
  const restrictedPublic=await token({client_id:publicURL},profiled),restrictedConfidential=await token({client_id:confidentialURL,client_assertion_type:assertionType,client_assertion:assertion(urlClient)},profiled);
  check('cimd-confidential','A profile that requires private_key_jwt documents refuses public ones and accepts confidential ones',invalidClient(restrictedPublic)&&restrictedConfidential.status===200);
  const statementURL=cimd('with-statement',{software_statement:rs256(publisherKey.privateKey,{kid:'publisher-1'},{iss:publisher,software_id:'tool',client_name:'Verified tool'})});
  d.cfg=complete;const statementFlow=await d.start('authorize',{client_id:statementURL,redirect_uri:'https://tools.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'stmt',browserBinding:'stmt'});
  const stmtUp=authorizationURL(statementFlow.response),stmtConsent=await d.input(statementFlow.actor,'google.callback',{state:stmtUp.searchParams.get('state'),code:a.issueGoogleCode(stmtUp.searchParams.get('nonce'),{},stmtUp.searchParams.get('code_challenge'),{authorization:stmtUp}),browserBinding:'stmt'});
  const forgedURL=cimd('forged-statement',{software_statement:rs256(otherKey.privateKey,{kid:'publisher-1'},{iss:publisher,client_name:'Forged'})});
  d.cfg=complete;const forgedFlow=(await d.start('authorize',{client_id:forgedURL,redirect_uri:'https://tools.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'forged',browserBinding:'forged'})).response;
  check('cimd-confidential','A software statement in a metadata document is verified, and its values take precedence',stmtConsent.body.clientName==='Verified tool'&&forgedFlow.status===400&&forgedFlow.body.error==='invalid_client');

  // ---- trust and key changes of metadata document clients ----
  const family=(id,clientId)=>a.records.set(JSON.stringify(['families',id]),{version:1,value:{client_id:clientId,subject:'alice',revoked:false}});
  const rotatingURL=cimd('rotating',{token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_methods_supported:['private_key_jwt'],grant_types:['client_credentials'],jwks:{keys:[{...clientKey.jwk,kid:'client-key'}]}});
  await token({client_id:rotatingURL,client_assertion_type:assertionType,client_assertion:assertion({client_id:rotatingURL})});family('rotating-family',rotatingURL);
  await token({client_id:rotatingURL,client_assertion_type:assertionType,client_assertion:assertion({client_id:rotatingURL})});
  const unchanged=a.records.get(JSON.stringify(['families','rotating-family'])).value.revoked===false;
  cimd('rotating',{token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_methods_supported:['private_key_jwt'],grant_types:['client_credentials'],jwks:{keys:[{...otherKey.jwk,kid:'client-key'}]}});
  await token({client_id:rotatingURL,client_assertion_type:assertionType,client_assertion:assertion({client_id:rotatingURL})});
  check('cimd-trust-revocation','When the keys in a document change since the last fetch, the client\'s refresh families are revoked',unchanged&&a.records.get(JSON.stringify(['families','rotating-family'])).value.revoked===true);
  const policyURL=cimd('policy',{redirect_uris:['https://tools.example/cb'],token_endpoint_auth_method:'none',token_endpoint_auth_methods_supported:['none']});family('policy-family',policyURL);
  d.cfg=profiled;await d.start('authorize',{client_id:policyURL,redirect_uri:'https://tools.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'policy',browserBinding:'policy'});
  check('cimd-trust-revocation','A terminal failure caused by the issuer\'s own policy revokes the client\'s refresh families at once',a.records.get(JSON.stringify(['families','policy-family'])).value.revoked===true);
  const invalidURL=cimd('invalid',{redirect_uris:['not a uri']});family('invalid-family',invalidURL);
  d.cfg=complete;await d.start('authorize',{client_id:invalidURL,redirect_uri:'https://tools.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'invalid',browserBinding:'invalid'});
  const strictRotating=cimd('strict-rotating',{});family('strict-family',strictRotating);
  d.cfg=strict;await d.start('authorize',{client_id:strictRotating,redirect_uri:'https://tools.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'strict-rot',browserBinding:'strict-rot'});
  check('cimd-trust-revocation','A document that is merely invalid, or a profile without the feature, revokes nothing',a.records.get(JSON.stringify(['families','invalid-family'])).value.revoked===false&&a.records.get(JSON.stringify(['families','strict-family'])).value.revoked===false&&a.records.get(JSON.stringify(['cimd-keys',strictRotating]))===undefined);

  // ---- the CIMD Service's documents ----
  const provisioned=await start('cimd-service',{operation:'provision',metadata:{client_name:'Dev tool',redirect_uris:['https://dev.example/cb']}});
  check('cimd-service-methods','A provisioned document advertises its authentication methods, even when only "none"',provisioned.status===201&&JSON.stringify(provisioned.body.document.token_endpoint_auth_methods_supported)==='["none"]');
  const keyed=await start('cimd-service',{operation:'provision',metadata:{client_name:'Keyed tool',redirect_uris:['https://dev.example/cb'],jwks:{keys:[{...clientKey.jwk,kid:'client-key'}]}}});
  check('cimd-service-methods','A client that supplies its public keys gets a private_key_jwt document',keyed.status===201&&keyed.body.document.token_endpoint_auth_method==='private_key_jwt'&&JSON.stringify(keyed.body.document.token_endpoint_auth_methods_supported)==='["private_key_jwt"]');
  const strictProvisioned=await start('cimd-service',{operation:'provision',metadata:{client_name:'Dev tool',redirect_uris:['https://dev.example/cb']}},strict);
  check('cimd-service-methods','Without JWT client authentication the service publishes the posted document as before',strictProvisioned.status===201&&strictProvisioned.body.document.token_endpoint_auth_methods_supported===undefined);

  // ---- logos shown from the issuer's own server (CIMD 03) ----
  const png='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==';
  a.documents.set('https://brand.example/logo.png',{status:200,body:{type:'image/png',data:png}});
  a.documents.set('https://brand.example/logo.svg',{status:200,body:{type:'image/svg+xml',data:Buffer.from('<svg xmlns="http://www.w3.org/2000/svg"><script>alert(1)</script></svg>').toString('base64')}});
  a.documents.set('https://brand.example/fake.png',{status:200,body:{type:'image/png',data:Buffer.from('<html>not an image</html>').toString('base64')}});
  const branded=(await register({client_name:'Branded',logo_uri:'https://brand.example/logo.png',redirect_uris:['https://brand.example/cb'],token_endpoint_auth_method:'none'})).body;
  const logoKey=record(branded.client_id).value.logo_image;
  check('logo-display','The logo is prefetched at registration and kept by the issuer',typeof logoKey==='string'&&a.records.get(JSON.stringify(['logos',logoKey]))?.value.data===png);
  const brandedConsent=await flow(branded,null,'brand-flow');
  check('logo-display','Consent shows the logo from the issuer\'s server, not from logo_uri',brandedConsent.body.logoImage===complete.issuer+'/logos/'+logoKey&&!brandedConsent.body.logoImage.includes('brand.example'));
  const served=await start('logo',{operation:'serve',key:logoKey});
  check('logo-display','The issuer serves the kept image with its own media type',served.status===200&&served.body.view==='image'&&served.body.type==='image/png'&&served.body.data===png&&/default-src 'none'/.test(served.headers['Content-Security-Policy']));
  const svgClient=(await register({client_name:'Scripted',logo_uri:'https://brand.example/logo.svg',redirect_uris:['https://brand.example/cb'],token_endpoint_auth_method:'none'})).body,fakeClient=(await register({client_name:'Fake',logo_uri:'https://brand.example/fake.png',redirect_uris:['https://brand.example/cb'],token_endpoint_auth_method:'none'})).body;
  const svgConsent=await flow(svgClient,null,'svg-flow');
  check('logo-display','A file that is not a valid raster image, or an SVG image the content security policy forbids, is never shown',record(svgClient.client_id).value.logo_image===undefined&&record(fakeClient.client_id).value.logo_image===undefined&&svgConsent.body.logoImage==='');
  const logoURL=cimd('logo',{logo_uri:'https://brand.example/logo.png'});
  d.cfg=complete;const logoFlow=await d.start('authorize',{client_id:logoURL,redirect_uri:'https://tools.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'s',flow:'logo-cimd',browserBinding:'logo-cimd'});
  const logoUp=authorizationURL(logoFlow.response),logoConsent=await d.input(logoFlow.actor,'google.callback',{state:logoUp.searchParams.get('state'),code:a.issueGoogleCode(logoUp.searchParams.get('nonce'),{},logoUp.searchParams.get('code_challenge'),{authorization:logoUp}),browserBinding:'logo-cimd'});
  check('logo-display','A metadata document client\'s logo is prefetched before its consent page',logoConsent.body.logoImage===complete.issuer+'/logos/'+logoKey);
  const before=a.effects.length,strictBranded=(await register({client_name:'Branded',logo_uri:'https://brand.example/logo.png',redirect_uris:['https://brand.example/cb']},strict)).body;
  check('logo-display','Without the feature nothing is fetched and no image is kept',record(strictBranded.client_id).value.logo_image===undefined&&!a.effects.slice(before).some(e=>e.data?.url==='https://brand.example/logo.png'));

  if(!declare){
   for(const c of cases)for(const name of c.checks)assert.ok(checks.some(k=>k.id===c.id&&k.name===name),'Undischarged XML check '+c.id+': '+name);
   for(const k of checks)assert.ok(cases.some(c=>c.id===k.id&&c.checks.includes(k.name)),'Undeclared assertion '+k.id+': '+k.name);
  }
  results.push({engine,checks});console.log(engine+': '+checks.length+' registration feature checks passed');
 }finally{await h.close();a.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
if(declare){
 const ids=[...new Set(results[0].checks.map(k=>k.id))];
 writeFileSync(xmlFile,'<?xml version=\'1.0\' encoding=\'utf-8\'?>\n<t:feature-suite xmlns:h="http://www.w3.org/1999/xhtml" xmlns:t="urn:corpo:tests" profile="complete" version="1">\n'+ids.map(id=>'  <t:scenario xml:id="'+id+'">\n    <h:section>\n'+(claimsOf[id]||[]).map(c=>'      <h:a rel="specification" href="../claims/registry.xml#'+c+'">'+c+'</h:a>\n').join('')+'    </h:section>\n'+results[0].checks.filter(k=>k.id===id).map(k=>'    <t:check name="'+esc(k.name)+'" />\n').join('')+'  </t:scenario>\n').join('')+'</t:feature-suite>\n');
 console.log('declared',ids.length,'scenarios in',xmlFile);
}else writeFileSync('evidence/registration-features.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n');
