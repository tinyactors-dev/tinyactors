// OpenID Connect Core 8 and 10: pairwise subject identifiers, encrypted ID tokens,
// signed and encrypted UserInfo responses and encrypted Request Objects, on the
// complete profile, and off on profiles that do not offer them. The client keys
// are made with WebCrypto here, as a relying party would hold them.
// Deterministic processors, embedded TinyActors.
import {actorRuntimes,execFileSync,writeFileSync} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters,b64} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {oidcKit,evidence,settleChecks,authorizationURL} from './testing/oidc-kit.mjs';
import {startAfterSignIn} from './testing/authorization-navigation.mjs';
import {generateEncryptionKey,publicPart,decrypt,encrypt,jweHeader,macSign,macVerify} from './protocol/jose-encryption.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/oidc-jose.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const without=(cfg,...features)=>({...cfg,features:{...cfg.features,optional:cfg.features.optional.filter(f=>!features.includes(f))}});
const unsigned=claims=>b64(JSON.stringify({alg:'none'}))+'.'+b64(JSON.stringify(claims))+'.';

for(const [engine,Type] of actorRuntimes([['tinyactors-embedded',EmbeddedHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),checks=[],random=createTestEntropy('oidc-jose/'+engine);
 const check=(name,condition)=>{assert.ok(condition,engine+': '+name);checks.push(name)};
 const complete={...config(undefined,undefined,'complete'),authenticationProcessor:'urn:corpo:authentication'};
 d.cfg=complete;const kit=oidcKit(d,a,random);
 const metadata=redirect=>({client_name:'JOSE RP',redirect_uris:[redirect],token_endpoint_auth_method:'none',grant_types:['authorization_code','implicit'],response_types:['code','id_token','id_token token'],scope:'openid profile email mcp:read'});
 // The same End-User signs in each time: the fixture authentication's subject.
 const user={claims:{name:'Pat Pairwise',email:'pat@example.com'}};
 try{
  // ---- OIDC Core 8: pairwise subject identifiers ----
  const publicClient=await kit.register(metadata('https://public.example/cb'));
  const pub=await kit.codeFlow(publicClient,{},{profile:user});
  const internal=pub.idToken.sub;
  const pairwise=async(redirect,extra={})=>{const c=await kit.register(metadata(redirect));kit.patchClient(c.client_id,{subject_type:'pairwise',...extra});return {...c,...extra}};
  const one=await pairwise('https://one.example/cb'),two=await pairwise('https://two.example/cb'),oneAgain=await pairwise('https://one.example/other-cb');
  const subOne=(await kit.codeFlow(one,{},{profile:user})).idToken.sub,subTwo=(await kit.codeFlow(two,{},{profile:user})).idToken.sub;
  const subOneLater=(await kit.codeFlow(one,{},{profile:user})).idToken.sub,subSameSector=(await kit.codeFlow(oneAgain,{},{profile:user})).idToken.sub;
  check('A pairwise client gets a subject of its own, not the End-User\'s local identifier',subOne!==internal&&!subOne.includes(internal)&&/^[A-Za-z0-9_-]{43}$/.test(subOne));
  check('Distinct Sector Identifiers give distinct subjects',subOne!==subTwo);
  check('The pairwise algorithm is deterministic: the same sector gives the same subject every time',subOne===subOneLater&&subOne===subSameSector);
  const salt=a.records.get(JSON.stringify(['pairwise','salt']))?.value.salt;
  check('The subject is keyed with the provider\'s secret salt, kept in its store, so no one else can reverse it',typeof salt==='string'&&salt.length>=43&&subOne!==(await import('./testing/deterministic-adapters.mjs')).hash('pairwise|one.example|'+internal+'|'));
  const sectored=await pairwise('https://three.example/cb',{sector_identifier_uri:'https://sector.example/uris.json'}),sectoredToo=await pairwise('https://four.example/cb',{sector_identifier_uri:'https://sector.example/other.json'});
  const subSector=(await kit.codeFlow(sectored,{},{profile:user})).idToken.sub,subSectorToo=(await kit.codeFlow(sectoredToo,{},{profile:user})).idToken.sub;
  check('With a sector_identifier_uri, its host is the Sector Identifier: clients of one sector share a subject',subSector===subSectorToo&&subSector!==subOne);
  const twoHosts=await kit.register({...metadata('https://five.example/cb'),redirect_uris:['https://five.example/cb','https://six.example/cb']});kit.patchClient(twoHosts.client_id,{subject_type:'pairwise'});
  const ambiguous=await kit.authorize(twoHosts,{},{profile:user});
  check('A pairwise client with several redirect hosts and no sector_identifier_uri gets no subject',ambiguous.params?.get('error')==='invalid_request'&&!ambiguous.params.get('code'));
  const plainSector=await pairwise('https://seven.example/cb',{sector_identifier_uri:'http://sector.example/uris.json'}),plainSectorFlow=await kit.authorize(plainSector,{},{profile:user});
  check('A sector_identifier_uri must use the https scheme',plainSectorFlow.params?.get('error')==='invalid_request');
  const userinfoPairwise=await kit.codeFlow(one,{scope:'openid email'},{profile:user}),pairwiseInfo=(await kit.userinfo(userinfoPairwise.token.access_token)).body;
  check('UserInfo returns the pairwise subject, the same as the ID token\'s',pairwiseInfo.sub===subOne&&userinfoPairwise.idToken.sub===subOne&&pairwiseInfo.email==='pat@example.com');
  const implicitPairwise=await kit.authorize(one,{response_type:'id_token'},{profile:user});
  check('The implicit ID token of a pairwise client has its pairwise subject',(await kit.verify(implicitPairwise.params.get('id_token'))).sub===subOne);
  const hint=(await kit.codeFlow(one,{},{profile:user})).token.id_token,hinted=await kit.authorize(one,{id_token_hint:hint},{profile:user});
  check('An id_token_hint with the pairwise subject is the same End-User',!!hinted.params?.get('code'));
  d.cfg=without(complete,'pairwise-subjects');
  check('An issuer that does not offer pairwise subjects gives every client the public subject',(await kit.codeFlow(one,{},{profile:user})).idToken.sub===internal);
  d.cfg=complete;

  // ---- OIDC Core 10.2: encrypted ID tokens ----
  const rsa=await generateEncryptionKey('RSA'),ec=await generateEncryptionKey('EC'),rotated=await generateEncryptionKey('RSA');
  const encClient=await kit.register(metadata('https://enc.example/cb'));
  kit.patchClient(encClient.client_id,{jwks:{keys:[{...publicPart(rsa.publicJwk),kid:'rp-enc-1',use:'enc',alg:'RSA-OAEP-256'},{...publicPart(ec.publicJwk),kid:'rp-ecdh-1',use:'enc'}]},id_token_encrypted_response_alg:'RSA-OAEP-256',id_token_encrypted_response_enc:'A128CBC-HS256'});
  const encrypted=await kit.authorize(encClient,{},{profile:user}),encryptedToken=await kit.token(encClient,encrypted.params.get('code'));
  const jwe=encryptedToken.body.id_token,header=jweHeader(jwe),opened=await decrypt({jwk:rsa.privateJwk},jwe);
  check('A client that registered ID token encryption gets a JWE from the Token Endpoint',encryptedToken.status===200&&jwe.split('.').length===5&&header.alg==='RSA-OAEP-256'&&header.enc==='A128CBC-HS256');
  check('The ID token is signed first, then encrypted: a Nested JWT whose plaintext is the provider\'s JWS',opened.valid&&header.cty==='JWT'&&(await kit.verify(opened.plaintext)).aud===encClient.client_id);
  check('The key is a public encryption key the client published, named by kid among several',header.kid==='rp-enc-1');
  check('Only the holder of the client\'s private key can decrypt it',!(await decrypt({jwk:rotated.privateJwk},jwe)).valid);
  const implicitEncrypted=await kit.authorize(encClient,{response_type:'id_token'},{profile:user}),implicitJWE=implicitEncrypted.params.get('id_token');
  check('The front channel\'s ID token is encrypted too',implicitJWE.split('.').length===5&&(await decrypt({jwk:rsa.privateJwk},implicitJWE)).valid);
  kit.patchClient(encClient.client_id,{id_token_encrypted_response_alg:'ECDH-ES',id_token_encrypted_response_enc:'A256GCM'});
  const ecdh=await kit.authorize(encClient,{},{profile:user}),ecdhToken=(await kit.token(encClient,ecdh.params.get('code'))).body.id_token,ecdhHeader=jweHeader(ecdhToken);
  check('ECDH-ES: an ephemeral key in epk, agreed with the client\'s published key',ecdhHeader.alg==='ECDH-ES'&&ecdhHeader.enc==='A256GCM'&&ecdhHeader.epk?.kty==='EC'&&ecdhHeader.kid==='rp-ecdh-1'&&(await decrypt({jwk:ec.privateJwk},ecdhToken)).valid);
  kit.patchClient(encClient.client_id,{id_token_encrypted_response_alg:'RSA-OAEP-256',id_token_encrypted_response_enc:'A256GCM',jwks:{keys:[{...publicPart(rsa.publicJwk),use:'enc'},{...publicPart(rotated.publicJwk),use:'enc'}]}});
  const noKid=await kit.authorize(encClient,{response_type:'id_token'},{profile:user});
  check('With several usable keys and none named by kid, no ID token is encrypted',noKid.params?.get('error')==='server_error'&&!noKid.params.get('id_token'));
  const jwksUri='https://enc.example/jwks.json';a.documents.set(jwksUri,{status:200,body:{keys:[{...publicPart(rsa.publicJwk),kid:'rp-enc-1',use:'enc'}]}});
  kit.patchClient(encClient.client_id,{jwks:undefined,jwks_uri:jwksUri});
  const before=(await kit.authorize(encClient,{response_type:'id_token'},{profile:user})).params.get('id_token');
  a.documents.set(jwksUri,{status:200,body:{keys:[{...publicPart(rotated.publicJwk),kid:'rp-enc-2',use:'enc'}]}});
  const after=(await kit.authorize(encClient,{response_type:'id_token'},{profile:user})).params.get('id_token');
  check('A client rotates its key at its jwks_uri: the next JWE uses the new key',jweHeader(before).kid==='rp-enc-1'&&jweHeader(after).kid==='rp-enc-2'&&(await decrypt({jwk:rotated.privateJwk},after)).valid&&!(await decrypt({jwk:rsa.privateJwk},after)).valid);
  a.documents.set(jwksUri,{status:200,body:{keys:[{...publicPart(rsa.publicJwk),kid:'rp-sig',use:'sig'}]}});
  const sigOnly=await kit.authorize(encClient,{response_type:'id_token'},{profile:user});
  check('A signing key is never used to encrypt',sigOnly.params?.get('error')==='server_error');
  kit.patchClient(encClient.client_id,{jwks_uri:undefined,jwks:{keys:[{...publicPart(rsa.publicJwk),kid:'rp-enc-1',use:'enc'}]},id_token_encrypted_response_alg:'RSA1_5'});
  const unsupportedAlg=await kit.authorize(encClient,{response_type:'id_token'},{profile:user});
  check('An algorithm the client registered that the provider cannot use encrypts nothing',unsupportedAlg.params?.get('error')==='server_error');
  kit.patchClient(encClient.client_id,{id_token_encrypted_response_alg:'RSA-OAEP-256',id_token_encrypted_response_enc:'A128GCM'});
  d.cfg=without(complete,'id-token-encryption');
  const notOffered=(await kit.authorize(encClient,{response_type:'id_token'},{profile:user})).params.get('id_token');
  check('An issuer that does not offer ID token encryption signs only',notOffered.split('.').length===3);
  d.cfg=complete;

  // ---- OIDC Core 5.3.2: signed and encrypted UserInfo ----
  const infoClient=await kit.register(metadata('https://info.example/cb'));
  kit.patchClient(infoClient.client_id,{userinfo_signed_response_alg:'RS256',jwks:{keys:[{...publicPart(rsa.publicJwk),kid:'rp-enc-1',use:'enc'}]}});
  const infoFlow=await kit.codeFlow(infoClient,{scope:'openid email'},{profile:user}),signedInfo=await kit.userinfo(infoFlow.token.access_token);
  const signedClaims=await kit.verify(signedInfo.body);
  check('A signed UserInfo response is a JWT of content type application/jwt',signedInfo.status===200&&signedInfo.headers['Content-Type']==='application/jwt'&&typeof signedInfo.body==='string');
  check('A signed UserInfo response has the OP as iss and the client as aud',signedClaims.iss===complete.issuer&&signedClaims.aud===infoClient.client_id&&signedClaims.email==='pat@example.com'&&signedClaims.sub===infoFlow.idToken.sub);
  kit.patchClient(infoClient.client_id,{userinfo_signed_response_alg:undefined,userinfo_encrypted_response_alg:'RSA-OAEP-256',userinfo_encrypted_response_enc:'A128CBC-HS256'});
  const encryptedInfo=await kit.userinfo(infoFlow.token.access_token),encryptedOpened=await decrypt({jwk:rsa.privateJwk},encryptedInfo.body);
  check('UserInfo may be encrypted without being signed: the plaintext is the Claims',encryptedInfo.headers['Content-Type']==='application/jwt'&&encryptedOpened.valid&&jweHeader(encryptedInfo.body).cty===undefined&&JSON.parse(encryptedOpened.plaintext).email==='pat@example.com');
  kit.patchClient(infoClient.client_id,{userinfo_signed_response_alg:'RS256'});
  const nestedInfo=await kit.userinfo(infoFlow.token.access_token),nestedOpened=await decrypt({jwk:rsa.privateJwk},nestedInfo.body);
  check('Signed and encrypted UserInfo is signed then encrypted, a Nested JWT',jweHeader(nestedInfo.body).cty==='JWT'&&(await kit.verify(nestedOpened.plaintext)).iss===complete.issuer);
  d.cfg=without(complete,'userinfo-signing','userinfo-encryption');
  const plainInfo=await kit.userinfo(infoFlow.token.access_token);
  check('An issuer that does not offer signed or encrypted UserInfo returns JSON',typeof plainInfo.body==='object'&&plainInfo.body.email==='pat@example.com');
  d.cfg=complete;

  // ---- OIDC Core 6.1, 6.3.1: encrypted Request Objects ----
  const providerKeys=await a.encryptionJWKS();
  check('The provider publishes its Request Object decryption key in its JWK Set, for encryption',providerKeys.length===1&&providerKeys[0].use==='enc'&&providerKeys[0].alg==='RSA-OAEP-256'&&typeof providerKeys[0].kid==='string');
  const roClient=await kit.register({...metadata('https://ro.example/cb'),request_object_signing_alg:'none'});
  const roRequest=kit.request(roClient),objectClaims={client_id:roClient.client_id,response_type:'code',scope:'openid',state:'from-encrypted-object',nonce:'n-1',redirect_uri:'https://ro.example/cb',code_challenge:roRequest.code_challenge,code_challenge_method:'S256'};
  const sealed=await encrypt({alg:'RSA-OAEP-256',enc:'A128CBC-HS256',jwk:providerKeys[0],kid:providerKeys[0].kid,cty:'JWT'},unsigned(objectClaims));
  const roStart=await d.start('authorize',{...roRequest,state:'outer',request:sealed});
  check('An encrypted Request Object is decrypted with the provider\'s key and used',roStart.response.body?.view==='authentication_redirect');
  const roDone=await (async()=>{const state=roStart.response.body.state;const signed=await d.input(roStart.actor,'authentication.callback',{state,browserBinding:roRequest.browserBinding,code:a.issueAuthenticationCode(state)});const r=await d.input(roStart.actor,'consent.submit',{csrf:signed.body.csrf,approve:true,browserBinding:roRequest.browserBinding});return authorizationURL(r)})();
  check('The decrypted Request Object\'s parameters take effect',roDone.searchParams.get('state')==='from-encrypted-object'&&!!roDone.searchParams.get('code'));
  const other=await generateEncryptionKey('RSA');
  const wrongKey=await encrypt({alg:'RSA-OAEP-256',enc:'A128CBC-HS256',jwk:publicPart(other.publicJwk),kid:providerKeys[0].kid},unsigned(objectClaims));
  const undecryptable=await startAfterSignIn(d,a,{...kit.request(roClient),request:wrongKey}); // its error after the sign-in (docs/PLAN.md decision 12)
  check('A Request Object that does not decrypt is refused with an error',authorizationURL(undecryptable.response).searchParams.get('error')==='invalid_request_object');
  const tampered=sealed.split('.');tampered[3]=(tampered[3][0]==='A'?'B':'A')+tampered[3].slice(1);
  const tamperedStart=await startAfterSignIn(d,a,{...kit.request(roClient),request:tampered.join('.')});
  check('A tampered encrypted Request Object is refused',authorizationURL(tamperedStart.response).searchParams.get('error')==='invalid_request_object');
  d.cfg=without(complete,'request-object-encryption');
  const notDecrypted=await startAfterSignIn(d,a,{...kit.request(roClient),request:sealed});
  check('An issuer that does not offer encrypted Request Objects refuses one',authorizationURL(notDecrypted.response).searchParams.get('error')==='invalid_request_object');
  d.cfg=complete;

  // ---- OIDC Core 10.1, 10.2, 16.19: JOSE keyed by the client_secret ----
  const macClient=await kit.register({...metadata('https://mac.example/cb'),token_endpoint_auth_method:'client_secret_jwt'});
  kit.patchClient(macClient.client_id,{id_token_signed_response_alg:'HS256'});
  const macFlow=await kit.authorize(macClient,{response_type:'id_token'},{profile:user}),macToken=macFlow.params.get('id_token');
  const macHeader=JSON.parse(Buffer.from(macToken.split('.')[0],'base64url'));
  check('An ID token for a client that registered HS256 is MAC-signed: alg is a MAC algorithm',macHeader.alg==='HS256');
  check('The MAC key is the octets of the UTF-8 representation of the client_secret',await macVerify(macClient.client_secret,macToken)&&!(await macVerify('another-secret-of-sufficient-length-000',macToken)));
  const macCode=await kit.authorize(macClient,{},{profile:user});
  const assertion=await macSign(macClient.client_secret,{typ:'JWT'},{iss:macClient.client_id,sub:macClient.client_id,aud:complete.issuer,jti:'mac-'+random(),exp:a.now()+60});
  const macTokenEndpoint=await kit.token(macClient,macCode.params.get('code'),{client_assertion_type:'urn:ietf:params:oauth:client-assertion-type:jwt-bearer',client_assertion:assertion,client_id:undefined});
  check('The Token Endpoint MAC-signs that client\'s ID token the same way',macTokenEndpoint.status===200&&await macVerify(macClient.client_secret,macTokenEndpoint.body.id_token));
  check('A registered client_secret holds at least the 32 octets an HS256 key needs',Buffer.byteLength(macClient.client_secret,'utf8')>=32);
  kit.patchClient(macClient.client_id,{client_secret_key:'too-short-a-secret'});
  const weak=await kit.authorize(macClient,{response_type:'id_token'},{profile:user});
  check('A client_secret shorter than the key the algorithm needs is never used as a JOSE key',weak.params?.get('error')==='server_error'&&!weak.params.get('id_token'));
  kit.patchClient(macClient.client_id,{client_secret_key:macClient.client_secret,id_token_signed_response_alg:'RS256',id_token_encrypted_response_alg:'dir',id_token_encrypted_response_enc:'A128CBC-HS256'});
  const dirToken=(await kit.authorize(macClient,{response_type:'id_token'},{profile:user})).params.get('id_token'),dirOpened=await decrypt({secret:macClient.client_secret},dirToken);
  check('dir: the content key is the left-most bits of the SHA-256 hash of the client_secret',jweHeader(dirToken).alg==='dir'&&dirOpened.valid&&(await kit.verify(dirOpened.plaintext)).aud===macClient.client_id);
  const longSecret='L'.repeat(70);kit.patchClient(macClient.client_id,{id_token_encrypted_response_enc:'A256CBC-HS512',client_secret_key:longSecret});
  const dir512=(await kit.authorize(macClient,{response_type:'id_token'},{profile:user})).params.get('id_token');
  check('A 512-bit content key is derived with SHA-512',jweHeader(dir512)?.enc==='A256CBC-HS512'&&(await decrypt({secret:longSecret},dir512)).valid);
  kit.patchClient(macClient.client_id,{client_secret_key:'s'.repeat(40)});
  const dirWeak=await kit.authorize(macClient,{response_type:'id_token'},{profile:user});
  check('A secret shorter than a 512-bit content key is not used for one',dirWeak.params?.get('error')==='server_error');
  kit.patchClient(macClient.client_id,{client_secret_key:macClient.client_secret,id_token_encrypted_response_alg:undefined,id_token_signed_response_alg:'HS256'});
  d.cfg=without(complete,'client-secret-jose');
  const noMac=(await kit.authorize(macClient,{response_type:'id_token'},{profile:user})).params.get('id_token');
  check('An issuer that does not offer JOSE keyed by the client_secret signs with its own key',JSON.parse(Buffer.from(noMac.split('.')[0],'base64url')).alg==='RS256');
  d.cfg=complete;

  // ---- OIDC Core 7.4: a Self-Issued OP signs with its device's key ----
  const siopActor=await h.spawn('self-issued',{cfg:{person:{claims:{name:'Pat on a phone'}}}});
  const siopConsent=await d.input(siopActor,'authorize',{params:{response_type:'id_token',client_id:'https://rp.example/cb',scope:'openid profile',nonce:'n-device',state:'s-device',_length:120}});
  const siopShared=await d.input(siopActor,'share',{});
  const siopToken=new URLSearchParams(new URL(siopShared.headers.Location).hash.slice(1)).get('id_token'),siopParts=siopToken.split('.'),siopClaims=JSON.parse(Buffer.from(siopParts[1],'base64url'));
  const {createPublicKey,verify:verifySignature,createHash}=await import('node:crypto');
  const deviceKey=createPublicKey({key:siopClaims.sub_jwk,format:'jwk'});
  check('A Self-Issued ID token is signed with the device key its sub_jwk carries, and sub is that key\'s thumbprint',siopConsent.status===200&&verifySignature('RSA-SHA256',Buffer.from(siopParts[0]+'.'+siopParts[1]),deviceKey,Buffer.from(siopParts[2],'base64url'))&&siopClaims.sub===createHash('sha256').update(JSON.stringify({e:siopClaims.sub_jwk.e,kty:'RSA',n:siopClaims.sub_jwk.n})).digest('base64url')&&siopClaims.name==='Pat on a phone');

  settleChecks(cases,checks);
  results.push({engine,checks});console.log(engine+': '+checks.length+' pairwise and JOSE checks passed');
 }finally{await h.close();a.close()}
}
writeFileSync('evidence/oidc-jose.xml',evidence(cases,results,fingerprint));
