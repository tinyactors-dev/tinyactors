// The last transport and cryptography features (final-transport stream), on the
// deterministic processors: ES256 with RFC 6979 deterministic ECDSA (RFC 8725
// 3.4), DPoP-bound access tokens and the DPoP challenge (RFC 9449, RFC 9728 5.1),
// attestation-based client authentication for loopback-redirect clients, and
// tls_client_auth by DNS name (RFC 8705; the TLS layer is final-transport-tls).
// Each is on in the complete profile and off in a strict one.
import {actorRuntimes,execFileSync,writeFileSync} from './testing/test-tools.mjs';
import {authorizationURL} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {createHash,createHmac,createPrivateKey,createPublicKey,generateKeyPairSync,sign,verify} from 'node:crypto';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash,b64} from './testing/deterministic-adapters.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {providerMetadata,resourceMetadata} from './gateway.mjs';
import {signES256,rfc6979Nonce} from './protocol/es256.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/final-transport.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];

const rsa=pem=>{const privateKey=createPrivateKey(pem),jwk=createPublicKey(privateKey).export({format:'jwk'});return{privateKey,jwk:{kty:'RSA',n:jwk.n,e:jwk.e}}};
const instance=rsa(unsafeFixtureKeys.google),otherInstance=rsa(unsafeFixtureKeys.rotation),attester=rsa(unsafeFixtureKeys['self-issued']);
const thumbprint=key=>hash('{"e":'+JSON.stringify(key.jwk.e)+',"kty":"RSA","n":'+JSON.stringify(key.jwk.n)+'}');
const rs256=(key,header,claims)=>{const message=b64(JSON.stringify({alg:'RS256',...header}))+'.'+b64(JSON.stringify(claims));return message+'.'+sign('RSA-SHA256',Buffer.from(message),key.privateKey).toString('base64url')};
const es256=(privateKey,header,claims)=>{const message=b64(JSON.stringify({alg:'ES256',...header}))+'.'+b64(JSON.stringify(claims));return message+'.'+sign('sha256',Buffer.from(message),{key:privateKey,dsaEncoding:'ieee-p1363'}).toString('base64url')};
const decode=jwt=>{const [h,c]=jwt.split('.');return{header:JSON.parse(Buffer.from(h,'base64url')),claims:JSON.parse(Buffer.from(c,'base64url'))}};
// An ECDSA signature R || S as ASN.1 DER (what JOSE forbids, RFC 7518 3.4).
const der=signature=>{const integer=bytes=>{let i=0;while(i<bytes.length-1&&bytes[i]===0)i++;let v=bytes.subarray(i);if(v[0]&0x80)v=Buffer.concat([Buffer.from([0]),v]);return Buffer.concat([Buffer.from([2,v.length]),v])};const body=Buffer.concat([integer(signature.subarray(0,32)),integer(signature.subarray(32))]);return Buffer.concat([Buffer.from([0x30,body.length]),body])};
const resign=(jwt,f)=>{const p=jwt.split('.');return p[0]+'.'+p[1]+'.'+Buffer.from(f(Buffer.from(p[2],'base64url'))).toString('base64url')};

for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'final-transport',authTimeAvailable:true}),h=new Type(a),d=new Scenario(h,a),checks=[];
 const check=(name,condition,detail='')=>{assert.ok(condition,engine+': '+name+' '+detail);if(!checks.includes(name))checks.push(name)};
 const complete=config(undefined,undefined,'complete'),strict=config(undefined,undefined,'oauth21'),strictOIDC=config(undefined,undefined,'oidc-dynamic');
 const start=async(cfg,chart,request)=>{d.cfg=cfg;return(await d.start(chart,request)).response};
 const register=async(cfg,metadata)=>{const r=await start(cfg,'register',metadata);assert.equal(r.status,201,JSON.stringify(r.body));return r.body};
 const auth=c=>({client_id:c.client_id,...(c.client_secret?{authMethod:'client_secret_basic',client_secret:c.client_secret}:{})});
 const call=(cfg,input)=>start(cfg,'resource',{rpcId:1,method:'tools/call',params:{name:'whoami'},...input});
 let serial=0;
 // The authorization endpoint through the upstream login and consent; returns the code.
 async function authorize(cfg,client,patch={}){
  const n=++serial,oidc=cfg.features.oidc&&/openid/.test(client.scope||'');
  const request={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:oidc?'openid mcp:read':'mcp:read',prompt:'consent',max_age:'600',state:'state-'+n,...(oidc?{nonce:'nonce-'+n}:{}),browserBinding:'browser-'+n,flow:'flow-'+n,...patch};
  d.cfg=cfg;const first=await d.start('authorize',request);const google=authorizationURL(first.response);
  assert.equal(google.origin,'https://accounts.google.com',JSON.stringify(first.response));
  const code=a.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google});
  let r=await d.input(first.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:request.browserBinding});
  assert.equal(r.body?.view,'consent',JSON.stringify(r));
  r=await d.input(first.actor,'consent.submit',{csrf:r.body.csrf,approve:true,browserBinding:request.browserBinding});
  const location=authorizationURL(r);assert.ok(location.searchParams.get('code'),JSON.stringify(r));return location.searchParams.get('code');
 }
 const pkce=()=>{const verifier=a.random()+a.random();return{verifier,patch:{code_challenge:hash(verifier),code_challenge_method:'S256'}}};
 const codeFor=async(cfg,client)=>{const p=pkce();return{code:await authorize(cfg,client,p.patch),verifier:p.verifier}};
 const redeem=(cfg,client,grant,extra={})=>start(cfg,'token',{...auth(client),grant_type:'authorization_code',code:grant.code,redirect_uri:client.redirect_uris[0],code_verifier:grant.verifier,...extra});
 const credentials=(cfg,client,extra={})=>start(cfg,'token',{...auth(client),grant_type:'client_credentials',scope:'mcp:read',...extra});
 try{
  // ---- ES256 with deterministic ECDSA (RFC 8725 3.4, RFC 6979, RFC 7518 3.4) ----
  {
   const io={hmac:async(k,m)=>new Uint8Array(createHmac('sha256',k).update(m).digest()),sha256:async m=>new Uint8Array(createHash('sha256').update(m).digest())};
   const x=0xC9AFA9D845BA75166B5C215767B1D6934E50C3DB36E89B127B8A622B120F6721n,sample=new TextEncoder().encode('sample');
   const k=(await rfc6979Nonce(x,await io.sha256(sample),io)).toString(16),vector=Buffer.from(await signES256(x,sample,io)).toString('hex');
   check('The signer reproduces RFC 6979\'s P-256 SHA-256 test vector: the same k and the same signature',k==='a6e3c57dd01abe90086538398355dd4c3b17aa873382b0f24d6129493d8aad60'&&vector==='efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716'+'f7cb1c942d657c41d436c7a1b6e29f65f3e900dbb9aff4064dc4ab2f843acda8',vector);
   const signed=async claims=>(await a.perform('urn:corpo:crypto','sign',{keyRef:'corpo',type:'at+jwt',claims,algorithm:'ES256'},'fixture'))[1].jwt;
   const claims={iss:complete.issuer,sub:'s',aud:complete.resource,iat:a.now(),exp:a.now()+300,jti:'j'};
   const first=await signed(claims),second=await signed(claims),other=await signed({...claims,jti:'k'});
   const jwk=a.signingKeys.ecJWKS()[0],input=Buffer.from(first.split('.').slice(0,2).join('.')),signature=Buffer.from(first.split('.')[2],'base64url');
   const nodeValid=verify('sha256',input,{key:createPublicKey({key:jwk,format:'jwk'}),dsaEncoding:'ieee-p1363'},signature);
   const webKey=await globalThis.crypto.subtle.importKey('jwk',{kty:'EC',crv:'P-256',x:jwk.x,y:jwk.y},{name:'ECDSA',namedCurve:'P-256'},false,['verify']);
   const webValid=await globalThis.crypto.subtle.verify({name:'ECDSA',hash:'SHA-256'},webKey,signature,input);
   check('The issuer signs the same claims twice to the same ES256 signature, which Node\'s and WebCrypto\'s ECDSA verifiers accept with the key the JWK Set publishes',first===second&&first!==other&&signature.length===64&&decode(first).header.alg==='ES256'&&decode(first).header.kid===jwk.kid&&jwk.alg==='ES256'&&jwk.crv==='P-256'&&nodeValid&&webValid);
   const oidcClient=metadata=>register(complete,{client_name:'Ledger',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code'],scope:'openid mcp:read',...metadata});
   const ecClient=await oidcClient({id_token_signed_response_alg:'ES256'}),rsClient=await oidcClient({});
   const ecTokens=(await redeem(complete,ecClient,await codeFor(complete,ecClient))).body,rsTokens=(await redeem(complete,rsClient,await codeFor(complete,rsClient))).body;
   const idSignature=Buffer.from(ecTokens.id_token.split('.')[2],'base64url'),idInput=Buffer.from(ecTokens.id_token.split('.').slice(0,2).join('.'));
   check('A client registered for ES256 ID tokens gets them signed ES256 by the issuer\'s P-256 key; another client keeps RS256',decode(ecTokens.id_token).header.alg==='ES256'&&decode(ecTokens.id_token).claims.aud===ecClient.client_id&&verify('sha256',idInput,{key:createPublicKey({key:jwk,format:'jwk'}),dsaEncoding:'ieee-p1363'},idSignature)&&decode(rsTokens.id_token).header.alg==='RS256'&&decode(ecTokens.access_token).header.alg==='RS256',JSON.stringify([ecTokens,rsTokens]));
   const esCfg={...complete,accessTokenSigningAlg:'ES256'};
   const service=await register(esCfg,{client_name:'Ledger batch',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
   const access=(await credentials(esCfg,service)).body.access_token,accepted=await call(esCfg,{bearer:access});
   check('A deployment that signs access tokens ES256 has them accepted by its resource',decode(access).header.alg==='ES256'&&accepted.status===200&&accepted.body.result.content[0].text===service.client_id,JSON.stringify(accepted.body));
   const fresh=async()=>(await credentials(esCfg,service)).body.access_token;
   const derToken=resign(await fresh(),s=>der(s)),truncated=resign(await fresh(),s=>s.subarray(0,63)),zeroR=resign(await fresh(),s=>Buffer.concat([Buffer.alloc(32),s.subarray(32)]));
   const swapped=(()=>{const t=access.split('.');return b64(JSON.stringify({...decode(access).header,alg:'RS256'}))+'.'+t[1]+'.'+t[2]})();
   const rsaToken=(await credentials(complete,service)).body.access_token;
   const refusedTokens=await Promise.all([derToken,truncated,zeroR,swapped,rsaToken].map(async t=>(await call(esCfg,{bearer:t})).status));
   check('A DER-encoded signature, a truncated signature, an R of zero and an alg header changed to RS256 are refused',refusedTokens.every(s=>s===401)&&decode(rsaToken).header.alg==='RS256',JSON.stringify(refusedTokens));
   const ecKey=generateKeyPairSync('ec',{namedCurve:'P-256'}),ecJWK=ecKey.publicKey.export({format:'jwk'});
   const keyClient=await register(complete,{client_name:'Nightly export',grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_signing_alg:'ES256',jwks:{keys:[{...ecJWK,kid:'ec-key',use:'sig'}]},scope:'mcp:read'});
   const assertion=()=>es256(ecKey.privateKey,{typ:'client-authentication+jwt',kid:'ec-key'},{iss:keyClient.client_id,sub:keyClient.client_id,aud:complete.issuer,exp:a.now()+300,jti:a.random()});
   const assertionType='urn:ietf:params:oauth:client-assertion-type:jwt-bearer';
   const viaES256=await start(complete,'token',{grant_type:'client_credentials',client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:assertion()});
   const viaDER=await start(complete,'token',{grant_type:'client_credentials',client_id:keyClient.client_id,client_assertion_type:assertionType,client_assertion:resign(assertion(),s=>der(s))});
   check('A private_key_jwt client with a P-256 key authenticates with an ES256 assertion; a DER-encoded assertion signature is refused',viaES256.status===200&&viaDER.body.error==='invalid_client',JSON.stringify([viaES256.body,viaDER.body]));
   const p384=generateKeyPairSync('ec',{namedCurve:'P-384'}).publicKey.export({format:'jwk'});
   const offCurve={...ecJWK,y:Buffer.from(Buffer.from(ecJWK.y,'base64url').map((byte,i)=>i===31?byte^1:byte)).toString('base64url')};
   const keyRegistration=keys=>start(complete,'register',{grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_signing_alg:'ES256',jwks:{keys},scope:'mcp:read'});
   const [curve384,notOnCurve]=[await keyRegistration([{...p384,kid:'k',use:'sig'}]),await keyRegistration([{...offCurve,kid:'k',use:'sig'}])];
   check('Registration refuses a signing key on another curve and a point that is not on P-256',curve384.status===400&&notOnCurve.status===400,JSON.stringify([curve384.body,notOnCurve.body]));
   const strictES=await start(strictOIDC,'register',{client_name:'Ledger',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code'],scope:'openid mcp:read',id_token_signed_response_alg:'ES256'});
   const completeMetadata=providerMetadata(complete),strictMetadata=providerMetadata(strictOIDC);
   check('The complete profile advertises ES256; a strict profile neither advertises nor registers it',completeMetadata.id_token_signing_alg_values_supported.includes('ES256')&&completeMetadata.token_endpoint_auth_signing_alg_values_supported.includes('ES256')&&!strictMetadata.id_token_signing_alg_values_supported.includes('ES256')&&strictES.status===400&&strictES.body.error==='invalid_client_metadata',JSON.stringify(strictES.body));
  }
  // ---- DPoP-bound access tokens and the DPoP challenge (RFC 9449; RFC 9728 5.1) ----
  {
   const tokenProof=key=>rs256(key,{typ:'dpop+jwt',jwk:key.jwk},{htm:'POST',htu:complete.issuer+'/token',iat:a.now(),jti:a.random()});
   const resourceProof=(key,token,patch={})=>rs256(key,{typ:'dpop+jwt',jwk:key.jwk},{htm:'POST',htu:complete.resource,iat:a.now(),jti:a.random(),ath:hash(token),...patch});
   const bound=await register(complete,{client_name:'Ledger agent',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read',dpop_bound_access_tokens:true});
   const unproven=await credentials(complete,bound);
   check('A client registered for DPoP-bound access tokens is refused a token without a proof',unproven.status===400&&unproven.body.error==='invalid_dpop_proof',JSON.stringify(unproven.body));
   const issued=await credentials(complete,bound,{dpop:tokenProof(instance)}),token=issued.body.access_token;
   check('With a proof its access token is of type DPoP and bound to the proof key\'s thumbprint',issued.status===200&&issued.body.token_type==='DPoP'&&decode(token).claims.cnf?.jkt===thumbprint(instance),JSON.stringify(issued.body));
   const replayed=resourceProof(instance,token),held=await call(complete,{bearer:token,scheme:'DPoP',dpop:replayed}),heldAgain=await call(complete,{bearer:token,scheme:'DPoP',dpop:resourceProof(instance,token)});
   check('The resource accepts the bound token with the DPoP scheme and a proof by the bound key for this request and this token',held.status===200&&held.body.result.content[0].text===bound.client_id&&heldAgain.status===200,JSON.stringify(held.body));
   const otherToken=(await credentials(complete,bound,{dpop:tokenProof(instance)})).body.access_token;
   const misuses=[await call(complete,{bearer:token}),await call(complete,{bearer:token,scheme:'DPoP',dpop:resourceProof(otherInstance,token)}),await call(complete,{bearer:token,scheme:'DPoP',dpop:resourceProof(instance,otherToken)}),await call(complete,{bearer:token,scheme:'DPoP',dpop:resourceProof(instance,token,{htu:complete.issuer+'/other'})}),await call(complete,{bearer:token,scheme:'DPoP',dpop:replayed}),await call(complete,{bearer:token,scheme:'DPoP'})];
   check('The bound token is refused with the Bearer scheme, with a proof by another key, for another token, for another URI, and with a replayed proof',misuses.every(r=>r.status===401),JSON.stringify(misuses.map(r=>r.status)));
   const anonymous=await call(complete,{bearer:''}),invalid=misuses[1].headers['WWW-Authenticate'],challenge=anonymous.headers['WWW-Authenticate'];
   const dpopPart=header=>header.slice(header.indexOf(', DPoP ')+2);
   check('A 401 offers the DPoP scheme beside Bearer, each with the resource_metadata parameter, and names invalid_token when a token was presented',/^Bearer resource_metadata="https:\/\/corpo\.dev\/\.well-known\/oauth-protected-resource\/mcp"/.test(challenge)&&dpopPart(challenge)==='DPoP algs="RS256", resource_metadata="'+complete.resourceMetadata+'", scope="mcp:read"'&&!/error=/.test(challenge)&&/^DPoP algs="RS256", resource_metadata="[^"]+", scope="mcp:read", error="invalid_token"$/.test(dpopPart(invalid)),JSON.stringify([challenge,invalid]));
   check('The resource and provider metadata advertise the DPoP algorithms',JSON.stringify(resourceMetadata(complete).dpop_signing_alg_values_supported)==='["RS256"]'&&JSON.stringify(providerMetadata(complete).dpop_signing_alg_values_supported)==='["RS256"]'&&resourceMetadata(strict).dpop_signing_alg_values_supported===undefined);
   const strictClient=await register(strict,{client_name:'Ledger agent',redirect_uris:['https://ledger.example/callback'],grant_types:['authorization_code'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read',dpop_bound_access_tokens:true});
   const strictIssued=await redeem(strict,strictClient,await codeFor(strict,strictClient),{dpop:tokenProof(instance)}),strictAnonymous=await call(strict,{bearer:''});
   check('A strict profile challenges with Bearer only and issues Bearer tokens to a client that asks for DPoP binding',strictIssued.status===200&&strictIssued.body.token_type==='Bearer'&&decode(strictIssued.body.access_token).claims.cnf===undefined&&!/DPoP/.test(strictAnonymous.headers['WWW-Authenticate']),JSON.stringify([strictIssued.body,strictAnonymous.headers]));
  }
  // ---- Attestation-based client authentication for loopback clients ----
  {
   const trusted={...complete,clientAttesters:[{iss:'https://attester.example',jwks:{keys:[{...attester.jwk,kid:'attester-1',use:'sig'}]}}]};
   const native=cfg=>register(cfg,{client_name:'Ledger desktop',application_type:'native',redirect_uris:['http://127.0.0.1/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],scope:'mcp:read'});
   const attestation=(client,{by=attester,iss='https://attester.example',sub=client.client_id,exp=a.now()+3600,key=instance}={})=>rs256(by,{typ:'oauth-client-attestation+jwt',kid:'attester-1'},{iss,sub,exp,iat:a.now(),cnf:{jwk:key.jwk}});
   const pop=(client,{by=instance,aud=complete.issuer,jti=a.random()}={})=>rs256(by,{typ:'oauth-client-attestation-pop+jwt'},{iss:client.client_id,aud,jti,iat:a.now()});
   const client=await native(trusted);
   const bare=await redeem(trusted,client,await codeFor(trusted,client));
   check('A deployment that trusts an attester refuses a code redemption by a loopback-redirect client without an attestation',bare.body.error==='invalid_client',JSON.stringify(bare.body));
   const reusedPop=pop(client),attested=await redeem(trusted,client,await codeFor(trusted,client),{clientAttestation:attestation(client),clientAttestationPoP:reusedPop});
   check('With an attestation from the trusted attester and a proof of possession by the attested key the loopback client redeems its code',attested.status===200&&typeof attested.body.access_token==='string',JSON.stringify(attested.body));
   const other=await native(trusted),stranger=rsa(unsafeFixtureKeys.encryption);
   const attempts=[{clientAttestation:attestation(client,{by:stranger}),clientAttestationPoP:pop(client)},{clientAttestation:attestation(client,{iss:'https://unknown.example'}),clientAttestationPoP:pop(client)},{clientAttestation:attestation(client,{sub:other.client_id}),clientAttestationPoP:pop(client)},{clientAttestation:attestation(client,{exp:a.now()-1}),clientAttestationPoP:pop(client)},{clientAttestation:attestation(client),clientAttestationPoP:pop(client,{by:otherInstance})},{clientAttestation:attestation(client),clientAttestationPoP:pop(client,{aud:'https://other.example'})},{clientAttestation:attestation(client),clientAttestationPoP:reusedPop}];
   const refused=[];for(const extra of attempts)refused.push((await redeem(trusted,client,await codeFor(trusted,client),extra)).body.error);
   check('An untrusted attester, an attestation for another client, an expired attestation, a proof by another key, a proof for another audience and a replayed proof are refused',refused.every(e=>e==='invalid_client'),JSON.stringify(refused));
   const web=await register(trusted,{client_name:'Ledger web',redirect_uris:['https://ledger.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],scope:'mcp:read'});
   const webRedeemed=await redeem(trusted,web,await codeFor(trusted,web));
   check('A client with an https redirect is not required to attest',webRedeemed.status===200,JSON.stringify(webRedeemed.body));
   const plain=await native(complete),strictNative=await native(strict);
   const untrustedDeployment=await redeem(complete,plain,await codeFor(complete,plain)),strictRedeemed=await redeem(strict,strictNative,await codeFor(strict,strictNative),{clientAttestation:'not.a.jwt',clientAttestationPoP:'x'});
   check('The complete profile advertises the attestation algorithms; without trusted attesters, or in a strict profile, a loopback client redeems without one',JSON.stringify(providerMetadata(complete).client_attestation_pop_signing_alg_values_supported)==='["RS256","ES256"]'&&providerMetadata(strict).client_attestation_signing_alg_values_supported===undefined&&untrustedDeployment.status===200&&strictRedeemed.status===200,JSON.stringify([untrustedDeployment.body,strictRedeemed.body]));
  }
  // ---- tls_client_auth matched by a DNS name (RFC 8705 2.1.2) ----
  {
   const certificate=(trusted,names=['jobs.ledger.example'])=>({thumbprint:hash('certificate:'+names.join(',')+trusted),subject:'CN=jobs',dnsNames:names,trusted});
   const named=await register(complete,{client_name:'Ledger jobs',grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_san_dns:'jobs.ledger.example',scope:'mcp:read'});
   const good=await credentials(complete,named,{clientCertificate:certificate(true)}),untrusted=await credentials(complete,named,{clientCertificate:certificate(false)}),wrong=await credentials(complete,named,{clientCertificate:certificate(true,['reports.ledger.example'])});
   check('A client matched by a DNS subjectAltName authenticates with a trusted certificate that names it, and not with an untrusted one',good.status===200&&untrusted.body.error==='invalid_client'&&wrong.body.error==='invalid_client',JSON.stringify([good.body,untrusted.body,wrong.body]));
   const boundClient=await register(complete,{client_name:'Ledger jobs bound',grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_san_dns:'jobs.ledger.example',tls_client_certificate_bound_access_tokens:true,scope:'mcp:read'});
   const boundToken=(await credentials(complete,boundClient,{clientCertificate:certificate(true)})).body.access_token;
   check('Its access token is unbound unless it registered for certificate-bound tokens',decode(good.body.access_token).claims.cnf===undefined&&decode(boundToken).claims.cnf['x5t#S256']===certificate(true).thumbprint);
  }
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' transport feature checks passed');
 }finally{await h.close();a.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/final-transport.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n');
