// Registered encryption and signing preferences, end to end (registration
// stream): a client registers them through the registration endpoint, with the
// enc omitted, and its ID tokens and UserInfo responses come signed, then
// encrypted with the default A128CBC-HS256, never compressed, the inner JWT
// explicitly typed (OIDC Registration 2, RFC 8725 3.6 and 3.11). Deterministic
// processors, embedded TinyActors.
import {actorRuntimes,execFileSync,writeFileSync} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {oidcKit,evidence,settleChecks} from './testing/oidc-kit.mjs';
import {generateEncryptionKey,publicPart,decrypt,encrypt,jweHeader,macVerify,validP256Point} from './protocol/jose-encryption.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/registration-jose.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const header=jws=>JSON.parse(Buffer.from(jws.split('.')[0],'base64url'));
for(const [engine,Type] of actorRuntimes([['tinyactors-embedded',EmbeddedHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),checks=[],random=createTestEntropy('registration-jose/'+engine);
 const check=(name,condition)=>{assert.ok(condition,engine+': '+name);checks.push(name)};
 const complete={...config(undefined,undefined,'complete'),authenticationProcessor:'urn:corpo:authentication'};
 d.cfg=complete;const kit=oidcKit(d,a,random);
 const user={claims:{name:'Robin Registered',email:'robin@example.com'}};
 try{
  const rsa=await generateEncryptionKey('RSA');
  const client=await kit.register({client_name:'Encrypting RP',redirect_uris:['https://encrypting.example/cb'],token_endpoint_auth_method:'none',scope:'openid email mcp:read',jwks:{keys:[{...publicPart(rsa.publicJwk),kid:'rp-enc',use:'enc'}]},id_token_encrypted_response_alg:'RSA-OAEP-256',userinfo_signed_response_alg:'RS256',userinfo_encrypted_response_alg:'RSA-OAEP-256'});
  check('The registration response states the default enc of each registered alg',client.id_token_encrypted_response_enc==='A128CBC-HS256'&&client.userinfo_encrypted_response_enc==='A128CBC-HS256');
  const flow=await kit.authorize(client,{scope:'openid email'},{profile:user}),token=await kit.token(client,flow.params.get('code'));
  const jwe=token.body.id_token,outer=jweHeader(jwe),opened=await decrypt({jwk:rsa.privateJwk},jwe);
  check('The ID token is encrypted with the registered alg and the default A128CBC-HS256',token.status===200&&jwe.split('.').length===5&&outer.alg==='RSA-OAEP-256'&&outer.enc==='A128CBC-HS256');
  check('It is signed, then encrypted: the plaintext is the provider\'s JWS, a Nested JWT',opened.valid&&outer.cty==='JWT'&&(await kit.verify(opened.plaintext)).aud===client.client_id);
  check('The inner JWT of the Nested JWT carries its typ',typeof header(opened.plaintext).typ==='string');
  const info=await kit.userinfo(token.body.access_token),infoHeader=jweHeader(info.body),infoOpened=await decrypt({jwk:rsa.privateJwk},info.body);
  check('UserInfo is signed with the registered alg, then encrypted with the default enc',info.headers['Content-Type']==='application/jwt'&&infoHeader.enc==='A128CBC-HS256'&&infoHeader.cty==='JWT'&&infoOpened.valid&&(await kit.verify(infoOpened.plaintext)).email==='robin@example.com');
  check('Nothing is compressed before it is encrypted: no zip header',outer.zip===undefined&&infoHeader.zip===undefined);
  // ---- every key management and content encryption the provider uses, registered through the real path ----
  const ec=await generateEncryptionKey('EC'),without=(...features)=>({...complete,features:{...complete.features,optional:complete.features.optional.filter(f=>!features.includes(f))}});
  const ecClient=await kit.register({client_name:'ECDH RP',redirect_uris:['https://ecdh.example/cb'],token_endpoint_auth_method:'none',scope:'openid email mcp:read',jwks:{keys:[{...publicPart(ec.publicJwk),kid:'rp-ec',use:'enc'}]},id_token_encrypted_response_alg:'ECDH-ES',id_token_encrypted_response_enc:'A256CBC-HS512'});
  const ecFlow=await kit.authorize(ecClient,{scope:'openid email'},{profile:user}),ecToken=(await kit.token(ecClient,ecFlow.params.get('code'))).body.id_token,ecHeader=jweHeader(ecToken),ecOpened=await decrypt({jwk:ec.privateJwk},ecToken);
  check('A client registers a P-256 key and ECDH-ES with A256CBC-HS512, and its ID token is encrypted with them',ecHeader.alg==='ECDH-ES'&&ecHeader.enc==='A256CBC-HS512'&&ecHeader.epk?.kty==='EC'&&ecOpened.valid&&(await kit.verify(ecOpened.plaintext)).aud===ecClient.client_id);
  const gcm=await kit.register({client_name:'GCM RP',redirect_uris:['https://gcm.example/cb'],token_endpoint_auth_method:'none',scope:'openid email mcp:read',jwks:{keys:[{...publicPart(rsa.publicJwk),kid:'rp-enc',use:'enc'}]},userinfo_encrypted_response_alg:'RSA-OAEP-256',userinfo_encrypted_response_enc:'A128GCM'});
  const gcmFlow=await kit.authorize(gcm,{scope:'openid email'},{profile:user}),gcmInfo=await kit.userinfo((await kit.token(gcm,gcmFlow.params.get('code'))).body.access_token);
  check('A128GCM registers for UserInfo and is used',jweHeader(gcmInfo.body).enc==='A128GCM'&&(await decrypt({jwk:rsa.privateJwk},gcmInfo.body)).valid);
  const offCurve={...publicPart(ec.publicJwk),y:ec.publicJwk.x};
  d.cfg=complete;const badKey=(await d.start('register',{redirect_uris:['https://ecdh.example/cb'],token_endpoint_auth_method:'none',jwks:{keys:[{...offCurve,kid:'bad',use:'enc'}]},id_token_encrypted_response_alg:'ECDH-ES'})).response;
  const privateKey=(await d.start('register',{redirect_uris:['https://ecdh.example/cb'],token_endpoint_auth_method:'none',jwks:{keys:[{...ec.privateJwk,kid:'private',use:'enc'}]}})).response;
  d.cfg=config(undefined,undefined,'oidc-dynamic');const dynamicEC=(await d.start('register',{redirect_uris:['https://ecdh.example/cb'],token_endpoint_auth_method:'none',jwks:{keys:[{...publicPart(ec.publicJwk),kid:'rp-ec',use:'enc'}]}})).response;d.cfg=complete;
  check('An EC key off the curve, or one with its private part, is refused; a profile without encryption takes no EC key',badKey.status===400&&privateKey.status===400&&dynamicEC.status===400);

  // ---- HS256 ID tokens and dir encryption, keyed by the client secret ----
  const secretRP=await kit.register({client_name:'Secret RP',redirect_uris:['https://secret-rp.example/cb'],token_endpoint_auth_method:'client_secret_basic',scope:'openid email mcp:read',id_token_signed_response_alg:'HS256',id_token_encrypted_response_alg:'dir',id_token_encrypted_response_enc:'A256CBC-HS512'});
  const secretFlow=await kit.authorize(secretRP,{scope:'openid email'},{profile:user}),secretToken=(await kit.token(secretRP,secretFlow.params.get('code'),{authMethod:'client_secret_basic',client_secret:secretRP.client_secret})).body;
  const dirHeader=jweHeader(secretToken.id_token||''),dirOpened=await decrypt({secret:secretRP.client_secret},secretToken.id_token||'');
  check('A confidential client registers HS256 ID tokens and dir with A256CBC-HS512: its ID token is MAC-signed, then encrypted, both with its secret',dirHeader?.alg==='dir'&&dirHeader.enc==='A256CBC-HS512'&&dirOpened.valid&&JSON.parse(Buffer.from(dirOpened.plaintext.split('.')[0],'base64url')).alg==='HS256'&&await macVerify(secretRP.client_secret,dirOpened.plaintext));
  const publicHS=(await d.start('register',{redirect_uris:['https://p.example/cb'],token_endpoint_auth_method:'none',id_token_signed_response_alg:'HS256'})).response,publicDir=(await d.start('register',{redirect_uris:['https://p.example/cb'],token_endpoint_auth_method:'none',jwks:{keys:[{...publicPart(rsa.publicJwk),use:'enc'}]},userinfo_encrypted_response_alg:'dir'})).response;
  check('A client without a secret cannot register HS256 ID tokens or dir encryption',publicHS.status===400&&publicDir.status===400);
  d.cfg=without('client-secret-jose');const noSecretJOSE=[(await d.start('register',{redirect_uris:['https://p.example/cb'],token_endpoint_auth_method:'client_secret_basic',id_token_signed_response_alg:'HS256'})).response,(await d.start('register',{redirect_uris:['https://p.example/cb'],token_endpoint_auth_method:'client_secret_basic',id_token_encrypted_response_alg:'dir'})).response];d.cfg=complete;
  check('Without client-secret-jose, HS256 ID tokens and dir are refused',noSecretJOSE.every(r=>r.status===400));

  // ---- the ECDH-ES ephemeral key is validated before use (RFC 8725 3.4) ----
  const goodJWE=await encrypt({alg:'ECDH-ES',enc:'A128GCM',jwk:publicPart(ec.publicJwk)},'hello'),goodEpk=jweHeader(goodJWE).epk;
  const p=0xffffffff00000001000000000000000000000000ffffffffffffffffffffffffn,coordinate=n=>Buffer.from(n.toString(16).padStart(64,'0'),'hex').toString('base64url');
  const vectors=[{...goodEpk,y:goodEpk.x},{kty:'EC',crv:'P-256',x:coordinate(0n),y:coordinate(0n)},{...goodEpk,x:coordinate(p)},{...goodEpk,crv:'P-384'},{...goodEpk,x:goodEpk.x.slice(1)}];
  check('A P-256 epk is checked by the partial public-key validation routine: on the curve, in range, not the point at infinity',validP256Point(goodEpk)&&vectors.every(v=>!validP256Point(v)));
  const forged=jwe=>{const parts=jwe.split('.'),header=JSON.parse(Buffer.from(parts[0],'base64url'));header.epk={...header.epk,y:header.epk.x};return [Buffer.from(JSON.stringify(header)).toString('base64url'),...parts.slice(1)].join('.')};
  check('A JWE whose epk is not a valid point is refused before any key agreement; a valid one decrypts',(await decrypt({jwk:ec.privateJwk},goodJWE)).valid&&!(await decrypt({jwk:ec.privateJwk},forged(goodJWE))).valid);

  // ---- a sector identifier document, fetched at registration (OIDC Core 8.1, Registration 5) ----
  a.documents.set('https://sector.example/uris.json',{status:200,body:['https://one.example/cb','https://two.example/cb']});
  const pairwise=uri=>kit.register({client_name:'Pairwise '+uri,redirect_uris:[uri],token_endpoint_auth_method:'none',scope:'openid email mcp:read',subject_type:'pairwise',sector_identifier_uri:'https://sector.example/uris.json'});
  const one=await pairwise('https://one.example/cb'),two=await pairwise('https://two.example/cb');
  const subOne=(await kit.codeFlow(one,{},{profile:user})).idToken.sub,subTwo=(await kit.codeFlow(two,{},{profile:user})).idToken.sub;
  const loner=await kit.register({client_name:'Loner',redirect_uris:['https://one.example/cb'],token_endpoint_auth_method:'none',scope:'openid email mcp:read',subject_type:'pairwise'});
  const subLoner=(await kit.codeFlow(loner,{},{profile:user})).idToken.sub;
  check('Clients registered with one sector document share the pairwise subject of its host',subOne===subTwo&&subOne!==subLoner);
  d.cfg=complete;const outsider=(await d.start('register',{redirect_uris:['https://three.example/cb'],token_endpoint_auth_method:'none',subject_type:'pairwise',sector_identifier_uri:'https://sector.example/uris.json'})).response;
  a.documents.set('https://sector.example/object.json',{status:200,body:{redirect_uris:['https://one.example/cb']}});
  const notArray=(await d.start('register',{redirect_uris:['https://one.example/cb'],token_endpoint_auth_method:'none',subject_type:'pairwise',sector_identifier_uri:'https://sector.example/object.json'})).response;
  check('A redirect URI outside the document, or a document that is not a JSON array, fails registration',outsider.status===400&&notArray.status===400);

  // ---- RFC 9470 with RFC 9728 5.1: a step-up challenge names the resource's metadata ----
  const stepUp={...complete,stepUpMaxAge:60},call=(bearer,name,cfg=stepUp)=>{d.cfg=cfg;return d.start('resource',{bearer,rpcId:1,method:'tools/call',params:{name}}).then(r=>r.response)};
  const stepFlow=await kit.authorize(client,{scope:'openid mcp:read'},{profile:user}),stepToken=(await kit.token(client,stepFlow.params.get('code'))).body.access_token;
  const recent=await call(stepToken,'recent-sign-in');
  check('A tool that needs a recent sign-in answers an access token whose auth_time is recent',recent.status===200&&Number(recent.body.result.content[0].text)===(await a.verifyJWT('corpo',stepToken)).claims.auth_time);
  a.advance(120);
  const stale=await call(stepToken,'recent-sign-in'),challenge=stale.headers['WWW-Authenticate']||'';
  check('An older sign-in gets a 401 challenge combining max_age with resource_metadata',stale.status===401&&/^Bearer /.test(challenge)&&/error="insufficient_user_authentication"/.test(challenge)&&/max_age="60"/.test(challenge)&&challenge.includes('resource_metadata="'+complete.resourceMetadata+'"'));
  const everyday=await call(stepToken,'whoami');
  check('Other tools do not ask for a recent sign-in',everyday.status===200);
  const strictCall=await call(stepToken,'recent-sign-in',{...stepUp,features:{...complete.features,optional:complete.features.optional.filter(f=>f!=='resource-step-up')}});
  check('Without the feature the resource has no such tool and challenges nothing',strictCall.status===200&&strictCall.body.error?.code===-32601);
  results.push({engine,checks});settleChecks(cases,checks);console.log(engine+': '+checks.length+' registered JOSE preference checks passed');
 }finally{await h.close();a.close()}
}
writeFileSync('evidence/registration-jose.xml',evidence(cases,results,fingerprint)+'\n');
