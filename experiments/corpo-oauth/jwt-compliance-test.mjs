import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {createHash,generateKeyPairSync,sign,constants} from 'node:crypto';
import https from 'node:https';
import dns from 'node:dns/promises';
import {syncBuiltinESMExports} from 'node:module';
import {execFileSync} from 'node:child_process';
import {readFileSync,writeFileSync} from 'node:fs';
import {Adapters,config,b64,NOW} from './adapters.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {Scenario} from './exercise.mjs';
import {sxmlPath} from './toolchain.mjs';
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/jwt-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const engines=new Set((process.env.TEST_JWT_ENGINES||'tinyactors-cli,tinyactors-embedded,xstate').split(','));
for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 if(!engines.has(engine))continue;
 const adapters=new Adapters(),host=new Type(adapters),driver=new Scenario(host,adapters),checks=[];driver.cfg=config(undefined,undefined,'oidc-dynamic');
 const check=(name,result)=>{assert.ok(result,name);checks.push(name)};
 try{
  const valid=adapters.jwt('google',{iss:'https://accounts.google.com',sub:'123',aud:config().googleClientId,iat:NOW,exp:NOW+300});
  check('RS256 canonical signature remains valid',(await adapters.verifyJWT('google',valid)).valid);
  const corrupted=valid.split('.');corrupted[2]=(corrupted[2][0]==='A'?'B':'A')+corrupted[2].slice(1);
  check('cryptographically invalid signatures are rejected',!(await adapters.verifyJWT('google',corrupted.join('.'))).valid);
  check('unsupported nested or encrypted JWTs are rejected',!(await adapters.verifyJWT('google',valid+'.extra.part')).valid);
  const parts=valid.split('.'),alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
  const last=parts[2].at(-1),alias=parts[2].slice(0,-1)+alphabet[alphabet.indexOf(last)+1];
  assert.deepEqual(Buffer.from(alias,'base64url'),Buffer.from(parts[2],'base64url'));
  check('noncanonical signature encoding is rejected',!(await adapters.verifyJWT('google',[parts[0],parts[1],alias].join('.'))).valid);
  const raw=(header,payload,key=adapters.keys.google.privateKey)=>{const message=b64(header)+'.'+b64(payload);return message+'.'+sign('RSA-SHA256',Buffer.from(message),{key,padding:constants.RSA_PKCS1_PADDING}).toString('base64url')};
  check('duplicate JOSE header members are rejected',!(await adapters.verifyJWT('google',raw('{"alg":"none","alg":"RS256"}','{}'))).valid);
  check('nonobject signed claims are rejected',!(await adapters.verifyJWT('google',raw('{"alg":"RS256"}','[]'))).valid);
  check('unsupported critical headers are rejected',!(await adapters.verifyJWT('google',raw('{"alg":"RS256","crit":["future"],"future":true}','{}'))).valid);
  check('algorithm confusion is rejected',!(await adapters.verifyJWT('google',raw('{"alg":"HS256"}','{}'))).valid);
  check('invalid UTF-8 JOSE JSON is rejected',!(await adapters.verifyJWT('google',raw('{"alg":"RS256"}',Buffer.from([0x7b,0x22,0x78,0x22,0x3a,0x22,0xff,0x22,0x7d])))).valid);
  check('valid UTF-8 JWT claim strings remain valid',(await adapters.verifyJWT('google',adapters.jwt('google',{name:'Õie'}))).valid);
  const original=adapters.keys.google;
  for(const [label,pair] of [['undersized RSA',generateKeyPairSync('rsa',{modulusLength:1024})],['non-RSA',generateKeyPairSync('ec',{namedCurve:'prime256v1'})]]){
   adapters.keys.google=pair;check(label+' signing key is rejected',assert.throws(()=>adapters.jwt('google',{sub:'123'}))!==null);
   const message=b64('{"alg":"RS256"}')+'.'+b64('{}');
   const forged=message+'.'+sign('SHA256',Buffer.from(message),pair.privateKey).toString('base64url');
   check(label+' verification key is rejected',!(await adapters.verifyJWT('google',forged)).valid);
  }
  adapters.keys.google=original;
  const jwtDecoded=await adapters.perform('urn:corpo:crypto','jwt-decode',{jwt:b64('{"alg":"none"}')+'.'+b64('{}')+'.'},0);
  check('explicit unsecured Request Object decoding remains available',jwtDecoded[1].valid&&jwtDecoded[1].unsecured);
  const unsecured=b64('{"alg":"none"}')+'.'+b64('{"sub":"123"}')+'.';
  check('authentication verifier never accepts an unsecured JWT',!(await adapters.verifyJWT('google',unsecured)).valid);
  check('default signing always emits RS256',JSON.parse(Buffer.from(adapters.jwt('google',{}).split('.')[0],'base64url')).alg==='RS256');
  const googleClaims=JSON.stringify({iss:'https://accounts.google.com',sub:'123',aud:config().googleClientId,iat:NOW,exp:NOW+300});
  const foreign=raw('{"alg":"RS256"}',googleClaims,adapters.signingKeys.keys.get(adapters.signingKeys.current).privateKey);
  check('Google issuer verification rejects the local issuer signing key',!(await adapters.verifyJWT('google',foreign)).valid);
  const local=adapters.jwt('corpo',{iss:driver.cfg.issuer,sub:'local'});
  check('local issuer verification rejects the Google signing key',!(await adapters.verifyJWT('corpo',valid)).valid);
  check('correct issuer key remains valid after wrong-key attempts',(await adapters.verifyJWT('google',valid)).valid&&(await adapters.verifyJWT('corpo',local)).valid);
  const savedRequest=https.request,savedLookup=dns.lookup;let ioCalls=0;
  try{
   https.request=()=>{ioCalls++;throw Error('JWT-controlled network access forbidden')};dns.lookup=async()=>{ioCalls++;throw Error('JWT-controlled DNS forbidden')};syncBuiltinESMExports();
   for(const header of [{jku:'https://attacker.invalid/jwks'},{x5u:'https://attacker.invalid/cert'},{jwk:{kty:'oct',k:'c2VjcmV0'}}]){
    const signed=raw(JSON.stringify({alg:'RS256',...header}),googleClaims);
    check(Object.keys(header)[0]+' does not replace the configured issuer key',(await adapters.verifyJWT('google',signed)).valid);
    const bad=raw(JSON.stringify({alg:'RS256',...header}),googleClaims,adapters.signingKeys.keys.get(adapters.signingKeys.current).privateKey);
    check(Object.keys(header)[0]+' cannot supply an attacker verification key',!(await adapters.verifyJWT('google',bad)).valid);
   }
   check('JOSE key location headers perform no DNS or HTTP requests',ioCalls===0);
  }finally{https.request=savedRequest;dns.lookup=savedLookup;syncBuiltinESMExports()}
  await driver.register();
  for(const [name,claims] of [
   ['upstream nonstring audience member',{aud:[config().googleClientId,17],azp:config().googleClientId}],
   ['upstream empty audience member',{aud:[config().googleClientId,''],azp:config().googleClientId}],
   ['upstream untrusted additional audience',{aud:[config().googleClientId,'https://untrusted.example'],azp:config().googleClientId}],
   ['upstream issuer signed under a different provider',{iss:driver.cfg.issuer}],
   ['upstream oversized subject',{sub:'s'.repeat(256)}],
   ['upstream non-ASCII subject',{sub:'subject-õ'}],
   ['upstream malformed optional auth_time',{auth_time:'yesterday'}],
   ['upstream future optional auth_time',{auth_time:NOW+86400}]
  ]){const response=await driver.authorize({googleClaims:claims});check(name+' is rejected before account mapping',isAuthorizationNavigation(response.response) && authorizationURL(response.response).searchParams.get('error')==='server_error');}
  const grant=await driver.authorize({googleClaims:{aud:[config().googleClientId],sub:'s'.repeat(255),iat:NOW-.5,auth_time:NOW-.5}});
  check('well-formed array audience and fractional NumericDate claims remain valid',!!grant.code);
  const token=await driver.token(grant);assert.equal(token.status,200);
  const access=(await adapters.verifyJWT('corpo',token.body.access_token)).claims;
  for(const [name,changes] of [['empty client_id',{client_id:''}],['empty jti',{jti:''}],['nonobject access claims',[]]]){
   const claims=Array.isArray(changes)?changes:{...access,...changes};
   const jwt=adapters.jwt('corpo',claims,'at+jwt');check(name+' access token is rejected',(await driver.resource(jwt)).status===401);
  }
  const signedAccess=token.body.access_token,accessHeader=JSON.parse(Buffer.from(signedAccess.split('.')[0],'base64url'));
  check('issued access token uses an explicit at+jwt type',accessHeader.typ==='at+jwt');
  check('issued access token uses RS256 asymmetric signing',accessHeader.alg==='RS256'&&(await adapters.verifyJWT('corpo',signedAccess)).valid);
  check('issued access scope and audience bind the requested resource',access.scope==='openid mcp:read'&&access.aud===driver.cfg.resource&&access.iss===driver.cfg.issuer);
  check('access token identity is separate from client identity',typeof access.sub==='string'&&access.sub!==access.client_id&&typeof access.client_id==='string'&&access.client_id===driver.clientId);
  for(const [name,jwt]of [
   ['ID token',token.body.id_token],
   ['generic JWT carrying access claims',adapters.jwt('corpo',access,'JWT')],
   ['access token with a corrupted signature',signedAccess.slice(0,-1)+(signedAccess.endsWith('A')?'B':'A')],
   ['unsecured access token',b64(JSON.stringify({alg:'none',typ:'at+jwt'}))+'.'+b64(JSON.stringify(access))+'.'],
   ['wrong issuer key access token',raw(JSON.stringify({alg:'RS256',typ:'at+jwt',kid:adapters.signingKeys.current}),JSON.stringify(access))],
   ['access token for another audience',adapters.jwt('corpo',{...access,aud:driver.cfg.issuer+'/other-resource'},'at+jwt')],
   ['access token with mismatching issuer',adapters.jwt('corpo',{...access,iss:'https://untrusted.example'},'at+jwt')]
  ])check(name+' cannot substitute for the resource access token',(await driver.resource(jwt)).status===401);
  check('application prefixed access type is accepted',(await driver.resource(adapters.jwt('corpo',access,'application/at+jwt'))).status===200);
  const noScope=await driver.resource(adapters.jwt('corpo',{...access,scope:'openid'},'at+jwt'));
  check('cryptographically valid insufficient scope is rejected',noScope.status===403&&noScope.body.error==='insufficient_scope');
  const hint=(await driver.start('authorize',{client_id:driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'openid mcp:read',code_challenge:'v'.repeat(43),code_challenge_method:'S256',prompt:'none',nonce:'hint-nonce',state:'hint-state',browserBinding:'hint-browser',flow:'hint-flow',id_token_hint:signedAccess})).response;check('access tokens cannot act as ID token hints',isAuthorizationNavigation(hint)&&authorizationURL(hint).searchParams.get('error')==='invalid_request');
  check('valid access token remains usable after malformed token attempts',(await driver.resource(token.body.access_token)).status===200);
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Unexecuted XML assertion '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' JWT compliance checks passed');
 }finally{await host.close();adapters.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Sources changed during JWT validation; rerun');
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/jwt-compliance.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="oidc-dynamic" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
