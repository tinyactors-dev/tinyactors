// OpenID Connect Core 9: client_secret_jwt and private_key_jwt at the Token
// Endpoint (charts/client-auth.scxml), each requirement of the assertion's Claims
// and parameters, on the complete profile, and their absence from a profile that
// does not offer JWT client authentication. Deterministic processors, embedded
// TinyActors.
import {actorRuntimes,execFileSync,writeFileSync} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {generateKeyPairSync,sign} from 'node:crypto';
import {EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {evidence,settleChecks} from './testing/oidc-kit.mjs';
import {macSign} from './protocol/jose-encryption.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/oidc-client-auth.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const b64=value=>Buffer.from(value).toString('base64url');
const refusedAuth=r=>[400,401].includes(r.status)&&r.body?.error==='invalid_client';
const TYPE='urn:ietf:params:oauth:client-assertion-type:jwt-bearer';

for(const [engine,Type] of actorRuntimes([['tinyactors-embedded',EmbeddedHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),checks=[];let jti=0;
 const check=(name,condition)=>{assert.ok(condition,engine+': '+name);checks.push(name)};
 const complete=config(undefined,undefined,'complete'),strict=config(undefined,undefined,'oidc-dynamic');
 const register=async(metadata,cfg=complete)=>{d.cfg=cfg;return (await d.start('register',metadata)).response};
 const token=async(fields,cfg=complete)=>{d.cfg=cfg;return (await d.start('token',{grant_type:'client_credentials',scope:'mcp:read',...fields})).response};
 // The issuer is the audience: RFC 7523bis (on in complete) accepts only it, and OIDC Core 9 accepts any intended audience.
 const claimsFor=(clientId,extra={})=>({iss:clientId,sub:clientId,aud:complete.issuer,jti:'assertion-'+(++jti),exp:a.now()+60,iat:a.now(),...extra});
 const key=generateKeyPairSync('rsa',{modulusLength:2048}),otherKey=generateKeyPairSync('rsa',{modulusLength:2048});
 const rs256=(claims,privateKey=key.privateKey)=>{const input=b64(JSON.stringify({alg:'RS256',kid:'client-key'}))+'.'+b64(JSON.stringify(claims));return input+'.'+sign('RSA-SHA256',Buffer.from(input),privateKey).toString('base64url')};
 try{
  // ---- private_key_jwt ----
  const keyed=await register({client_name:'Signed job',grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',jwks:{keys:[{...key.publicKey.export({format:'jwk'}),kid:'client-key',use:'sig',alg:'RS256'}]},scope:'mcp:read'});
  assert.equal(keyed.status,201,JSON.stringify(keyed.body));const id=keyed.body.client_id;
  const ok=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id))});
  check('A client that registered a public key authenticates with a JWT it signs with that key',ok.status===200&&!!ok.body.access_token);
  check('The assertion is sent as client_assertion, with the jwt-bearer client_assertion_type',ok.status===200);
  const otherSigner=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id),otherKey.privateKey)});
  check('An assertion signed with another key is refused',refusedAuth(otherSigner));
  for(const [label,extra] of [['iss',{iss:'someone-else'}],['sub',{sub:'someone-else'}]]){
   const refused=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id,extra))});
   check('private_key_jwt: an assertion whose '+label+' is not the client_id is refused',refusedAuth(refused));
  }
  const issuerAudience=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id,{aud:complete.issuer}))});
  const wrongAudience=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id,{aud:'https://other-as.example/token'}))});
  const endpointAudience=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id,{aud:complete.issuer+'/token'}))});
  check('private_key_jwt: the server verifies it is an intended audience (its issuer identifier; the token endpoint refused under RFC 7523bis)',issuerAudience.status===200&&refusedAuth(wrongAudience)&&refusedAuth(endpointAudience));
  const once=claimsFor(id),first=await token({client_assertion_type:TYPE,client_assertion:rs256(once)}),again=await token({client_assertion_type:TYPE,client_assertion:rs256(once)});
  check('private_key_jwt: a jti is used once',first.status===200&&refusedAuth(again));
  const expired=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id,{exp:a.now()}))}),noExp=await token({client_assertion_type:TYPE,client_assertion:rs256((({exp,...rest})=>rest)(claimsFor(id)))});
  check('private_key_jwt: an assertion at or after its exp, or without one, is not accepted',refusedAuth(expired)&&refusedAuth(noExp));
  const noJti=await token({client_assertion_type:TYPE,client_assertion:rs256((({jti,...rest})=>rest)(claimsFor(id)))});
  check('private_key_jwt: an assertion without a jti is refused',refusedAuth(noJti));
  const noIat=await token({client_assertion_type:TYPE,client_assertion:rs256((({iat,...rest})=>rest)(claimsFor(id)))});
  check('private_key_jwt: iat is optional',noIat.status===200);
  const extraClaims=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id,{purpose:'nightly report',extension:{x:1}}))});
  check('private_key_jwt: Claims the server does not understand are ignored',extraClaims.status===200);
  const wrongType=await token({client_assertion_type:'urn:ietf:params:oauth:client-assertion-type:saml2-bearer',client_assertion:rs256(claimsFor(id))});
  check('private_key_jwt: another client_assertion_type is refused',refusedAuth(wrongType));
  const elsewhere=await token({client_assertion_type:TYPE,assertion:rs256(claimsFor(id))});
  check('private_key_jwt: an assertion in any parameter but client_assertion authenticates nobody',refusedAuth(elsewhere));

  // ---- client_secret_jwt ----
  const shared=await register({client_name:'Shared secret job',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_jwt',scope:'mcp:read'});
  assert.equal(shared.status,201,JSON.stringify(shared.body));const sid=shared.body.client_id,secret=shared.body.client_secret;
  const hs256=(claims,key=secret)=>macSign(key,{typ:'JWT'},claims);
  const macOk=await token({client_assertion_type:TYPE,client_assertion:await hs256(claimsFor(sid))});
  check('A client authenticates with a JWT whose HMAC key is its client_secret',macOk.status===200);
  const macWrong=await token({client_assertion_type:TYPE,client_assertion:await hs256(claimsFor(sid),'x'.repeat(43))});
  check('An HMAC made with another secret is refused',refusedAuth(macWrong));
  for(const [label,extra] of [['iss',{iss:'someone-else'}],['sub',{sub:'someone-else'}]]){
   const refused=await token({client_assertion_type:TYPE,client_assertion:await hs256(claimsFor(sid,extra))});
   check('client_secret_jwt: an assertion whose '+label+' is not the client_id is refused',refusedAuth(refused));
  }
  const macAudience=await token({client_assertion_type:TYPE,client_assertion:await hs256(claimsFor(sid,{aud:'https://other-as.example'}))});
  check('client_secret_jwt: the server verifies it is an intended audience',refusedAuth(macAudience));
  const macOnce=claimsFor(sid),macFirst=await token({client_assertion_type:TYPE,client_assertion:await hs256(macOnce)}),macAgain=await token({client_assertion_type:TYPE,client_assertion:await hs256(macOnce)});
  check('client_secret_jwt: a jti is used once',macFirst.status===200&&refusedAuth(macAgain));
  const macExpired=await token({client_assertion_type:TYPE,client_assertion:await hs256(claimsFor(sid,{exp:a.now()-1}))});
  check('client_secret_jwt: an expired assertion is not accepted',refusedAuth(macExpired));
  const macNoIat=await token({client_assertion_type:TYPE,client_assertion:await hs256((({iat,...rest})=>rest)(claimsFor(sid)))});
  check('client_secret_jwt: iat is optional',macNoIat.status===200);
  const macExtra=await token({client_assertion_type:TYPE,client_assertion:await hs256(claimsFor(sid,{note:'ignored'}))});
  check('client_secret_jwt: Claims the server does not understand are ignored',macExtra.status===200);
  const macType=await token({client_assertion_type:'jwt',client_assertion:await hs256(claimsFor(sid))});
  check('client_secret_jwt: another client_assertion_type is refused',refusedAuth(macType));
  const macWithSecret=await token({client_assertion_type:TYPE,client_assertion:await hs256(claimsFor(sid)),client_secret:secret,authMethod:'client_secret_post'});
  check('client_secret_jwt: the assertion is the one mechanism, never with the secret beside it',refusedAuth(macWithSecret));

  // ---- a profile without JWT client authentication ----
  const strictJob=await register({grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',jwks:{keys:[{...key.publicKey.export({format:'jwk'}),kid:'client-key'}]}},strict);
  check('An issuer that does not offer JWT client authentication does not register it',strictJob.status===400);
  const ignored=await token({client_assertion_type:TYPE,client_assertion:rs256(claimsFor(id))},strict);
  check('Nor does it authenticate a client by an assertion',refusedAuth(ignored)||ignored.status===400);

  settleChecks(cases,checks);
  results.push({engine,checks});console.log(engine+': '+checks.length+' JWT client authentication checks passed');
 }finally{await h.close();a.close()}
}
writeFileSync('evidence/oidc-client-auth.xml',evidence(cases,results,fingerprint));
