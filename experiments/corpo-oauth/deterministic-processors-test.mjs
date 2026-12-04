import assert from 'node:assert/strict';
import {readFileSync,writeFileSync,mkdirSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {generateKeyPairSync} from 'node:crypto';
// Two public keys for select-key, made once so both replays see the same.
const testKeys=[1,2].map(()=>generateKeyPairSync('rsa',{modulusLength:1024}).publicKey.export({format:'jwk'}));
import {compileContracts} from './verify/contract.mjs';
import {DeterministicAdapters,deterministicEffects,MissingFixtureError,NOW,hash} from './testing/deterministic-adapters.mjs';
const started=performance.now();
const saved={fetch:globalThis.fetch,now:Date.now,random:Math.random};
globalThis.fetch=()=>{throw Error('Forbidden network')};Date.now=()=>{throw Error('Forbidden wall clock')};Math.random=()=>{throw Error('Forbidden entropy')};
let first;
try{
 async function exercise(){
  const a=new DeterministicAdapters({seed:'repeatable-input'}),seen=new Set();
  const call=async(type,event,d={})=>{seen.add(type+':'+event);return a.perform('urn:corpo:'+type,event,d,7)};
  const state='fixture-state';const started=await call('authentication','authentication.start',{state,issuer:'https://fixture.auth.example',requestId:'r',flow:'f',browserBinding:'browser',prompt:'login',requireAuthTime:true,callbackUri:'https://corpo.dev/login/authentication/callback'});
  assert.equal(started[1].state,state);assert.equal(new URL(started[1].redirect_uri).protocol,'https:');
  const brokerCode=a.issueAuthenticationCode(state,{subject:'trusted-subject'});
  const authenticated=await call('authentication','authentication.complete',{state,callback:{code:brokerCode,subject:'attacker-subject',auth_time:0}});assert.equal(authenticated[1].subject,'trusted-subject');assert.equal(authenticated[1].auth_time,NOW);
  assert.equal((await call('authentication','authentication.complete',{state,callback:{code:brokerCode}}))[1].ok,false);
  assert.equal((await call('clock','now'))[1].seconds,NOW);a.advance(10);assert.equal((await call('clock','now'))[1].seconds,NOW+10);
  const random=(await call('crypto','random',{count:2}))[1].values;assert.notEqual(random[0],random[1]);
  assert.equal((await call('crypto','hash',{value:'abc'}))[1].digest,hash('abc'));
  assert.equal((await call('crypto','oidc-hash',{value:'abc'}))[1].digest,'ungWv48Bz-pBQUDeXa4iIw');
  // RFC 7638 3.1: the example RSA key's thumbprint; an EC key; a private member is not bare; no key, no thumbprint.
  {const n=Buffer.from('d2fc7b6a0a1e6c67104aeb8f88b257669b4df679ddad099b5c4a6cd9a88015b5a133bf0b856c7871b6df000b554fceb3c2ed512bb68f145c6e8434752fab52a1cfc124408f79b58a4578c16428855789f7a249e384cb2d9fae2d67fd96fb926c198e077399fdc815c0af097dde5aadeff44de70e827f4878432439bfeeb96068d0474fc50d6d90bf3a98dfaf1040c89c02d692ab3b3c2896609d86fd73b774ce0740647ceeeaa310bd12f985a8eb9f59fdd426cea5b2120f4f2a34bcab764b7e6c54d6840238bcc40587a59e66ed1f33894577635c470af75cf92c20d1da43e1bfc419e222a6f0d0bb358c5e38f9cb050aeafe904814f1ac1aa49cca9ea0ca83','hex').toString('base64url'),e='AQAB';
   const rsa=(await call('crypto','jwk-thumbprint',{jwk:{kty:'RSA',n,e,alg:'RS256',kid:'2011-04-29'}}))[1];assert.deepEqual(rsa,{valid:true,thumbprint:'NzbLsXh8uDCcd-6MNwXF4W_7noWXFZAfHkxZsRGC9Xs',bare:true});
   const ec=(await call('crypto','jwk-thumbprint',{jwk:{kty:'EC',crv:'P-256',x:'x',y:'y'}}))[1];assert.equal(ec.thumbprint,hash('{"crv":"P-256","kty":"EC","x":"x","y":"y"}'));
   assert.equal((await call('crypto','jwk-thumbprint',{jwk:{kty:'RSA',n,e,d:'secret'}}))[1].bare,false);
   assert.deepEqual((await call('crypto','jwk-thumbprint',{jwk:{kty:'oct',k:'k'}}))[1],{valid:false,thumbprint:'',bare:false});}
  // select-key: the one key for a JWS header (RFC 7515 4.1.4, RFC 7523 3) or for encryption (OIDC Core 10.2); public-key-set (RFC 7517 5).
  {const [r1,r2]=testKeys,signing=[{...r1,kid:'a'},{...r2,kid:'b'}];
  assert.equal((await call('crypto','select-key',{keys:signing,use:'sig',header:{alg:'RS256',kid:'b'},algorithms:['RS256']}))[1].kid,'b');
  assert.equal((await call('crypto','select-key',{keys:signing,use:'sig',header:{alg:'RS256'},algorithms:['RS256']}))[1].found,false);
  assert.equal((await call('crypto','select-key',{keys:[{...r1,d:'private'}],use:'sig',header:{alg:'RS256'},algorithms:['RS256']}))[1].found,false);
  const encryption=(await call('crypto','select-key',{keys:[{...r1,use:'sig'},{...r2,use:'enc',kid:'e'}],use:'enc',alg:'RSA-OAEP-256'}))[1];
  assert.deepEqual(encryption,{found:true,jwk:{kty:'RSA',n:r2.n,e:r2.e},kid:'e'});
  assert.equal((await call('crypto','select-key',{keys:[],use:'enc',alg:'ECDH-ES'}))[1].found,false);
  assert.equal((await call('crypto','public-key-set',{jwks:{keys:signing}}))[1].valid,true);
  assert.equal((await call('crypto','public-key-set',{jwks:{keys:[signing[0],signing[0]]}}))[1].valid,false);}
  // image-check (CIMD 03): a PNG's signature, not another type's; secret-strength (OIDC Core 16.19): 32 octets for HS256, 64 for A256CBC-HS512.
  assert.equal((await call('crypto','image-check',{type:'image/png',data:'iVBORw0KGgoAAAANSUhEUg=='}))[1].valid,true);
  assert.equal((await call('crypto','image-check',{type:'image/jpeg',data:'iVBORw0KGgoAAAANSUhEUg=='}))[1].valid,false);
  assert.equal((await call('crypto','secret-strength',{secret:'x'.repeat(32)}))[1].strong,true);
  assert.equal((await call('crypto','secret-strength',{secret:'x'.repeat(32),enc:'A256CBC-HS512'}))[1].strong,false);
  const signed=(await call('crypto','sign',{keyRef:'corpo',claims:{sub:'alice',iat:NOW},type:'JWT'}))[1].jwt;
  assert.equal((await call('crypto','verify',{keyRef:'corpo',jwt:signed}))[1].valid,true);
  assert.equal((await call('crypto','verify',{keyRef:'google',jwt:signed}))[1].valid,false);
  const changed=signed.slice(0,-1)+(signed.endsWith('A')?'B':'A');assert.equal((await call('crypto','verify',{keyRef:'corpo',jwt:changed}))[1].valid,false);
  // OIDC Core 7, 10 (oidc stream): JWE with seeded randomness, MAC signatures, the Self-Issued OP's device key.
  const sealedJWE=(await call('crypto','encrypt',{plaintext:'payload',alg:'dir',enc:'A128CBC-HS256',secret:'s'.repeat(32)}))[1];assert.equal(sealedJWE.valid,true);assert.equal(sealedJWE.jwe.split('.').length,5);
  assert.equal((await call('crypto','decrypt',{keyRef:'corpo',jwe:sealedJWE.jwe}))[1].valid,false);
  const macJWT=(await call('crypto','mac-sign',{secret:'k'.repeat(32),type:'JWT',claims:{iss:'client'}}))[1].jwt;assert.equal((await call('crypto','mac-signature',{secret:'k'.repeat(32),jwt:macJWT}))[1].valid,true);
  assert.equal((await call('crypto','public-key',{keyRef:'self-issued'}))[1].jwk.kty,'RSA');
  assert.equal((await call('crypto','jwt-decode',{jwt:signed}))[1].claims.sub,'alice');
  assert.equal((await call('crypto','jwt-decode',{jwt:'bad'}))[1].valid,false);
  // expect: the processor checks the token's shape and answers conforms (RFC 9068 for an access token).
  {const at=(await call('crypto','sign',{keyRef:'corpo',type:'at+jwt',claims:{iss:'https://corpo.dev',aud:'https://api.corpo.dev',sub:'alice',client_id:'c',jti:'j',exp:NOW+60,iat:NOW,scope:'read'}}))[1].jwt;
  const expect={kind:'access-token',issuer:'https://corpo.dev',audience:'https://api.corpo.dev'};
  assert.equal((await call('crypto','verify',{keyRef:'corpo',jwt:at,expect}))[1].conforms,true);
  assert.equal((await call('crypto','jwt-decode',{jwt:at,expect:{...expect,audience:'https://other.example'}}))[1].conforms,false);
  assert.equal((await call('crypto','jwt-decode',{jwt:signed,expect}))[1].conforms,false);
  assert.equal((await call('crypto','jwt-decode',{jwt:signed}))[1].conforms,undefined);}
  assert.equal((await call('crypto','request-signature',{jwt:signed,jwk:a.signingKeys.jwks()[0]}))[1].valid,true);
  assert.equal((await call('crypto','request-signature',{jwt:signed,jwk:{}}))[1].valid,false);
  // client_secret_jwt (registration stream): an HS256 assertion verifies with its secret only.
  {const {macSign}=await import('./protocol/jose-encryption.mjs');const mac=await macSign('client-secret',{typ:'client-authentication+jwt'},{sub:'client'});
   assert.equal((await call('crypto','mac-signature',{jwt:mac,secret:'client-secret'}))[1].valid,true);
   assert.equal((await call('crypto','mac-signature',{jwt:mac,secret:'guessed'}))[1].valid,false);}
  assert.equal((await call('crypto','key-status'))[1].current,'corpo-1');
  await call('crypto','key-maintain',{now:NOW+10,rotate:true,retainSeconds:600});
  assert.equal((await call('crypto','verify',{keyRef:'corpo',jwt:signed}))[1].valid,true);
  await call('crypto','key-maintain',{now:NOW+610,rotate:false,retainSeconds:600});
  assert.equal((await call('crypto','verify',{keyRef:'corpo',jwt:signed}))[1].valid,false);
  const base={namespace:'clients',key:'a'},value={nested:{scope:'mcp:read'}};
  assert.equal((await call('store','get',base))[1].found,false);
  assert.equal((await call('store','insert',{...base,value}))[1].inserted,true);value.nested.scope='mutation';
  assert.equal((await call('store','insert',{...base,value:{different:true}}))[1].inserted,false);
  let read=(await call('store','get',base))[1];assert.equal(read.value.nested.scope,'mcp:read');read.value.nested.scope='mutated-read';
  assert.equal((await call('store','get',base))[1].value.nested.scope,'mcp:read');
  const race=await Promise.all([call('store','cas',{...base,version:1,value:{race:'first'}}),call('store','cas',{...base,version:1,value:{race:'second'}})]);
  assert.deepEqual(race.map(r=>r[1].updated),[true,false]);
  await call('store','put',{...base,value:{version:3}});assert.equal((await call('store','get',base))[1].version,3);
  await call('store','insert',{namespace:'auth-budget',key:'expired',value:{expires:NOW}});
  await call('store','insert',{namespace:'auth-budget',key:'active',value:{expires:NOW+1000}});
  assert.equal((await call('store','collect-budget',{now:NOW+1}))[1].removed,1);
  await call('store','insert',{namespace:'families',key:'owned',value:{client_id:'client-a',revoked:false}});
  await call('store','insert',{namespace:'families',key:'foreign',value:{client_id:'client-b',revoked:false}});
  assert.equal((await call('store','revoke-client-families',{clientId:'client-a'}))[1].revoked,1);
  assert.equal((await call('store','revoke-client-families',{clientId:'client-a'}))[1].revoked,0);
  assert.equal((await call('store','get',{namespace:'families',key:'owned'}))[1].value.revoked,true);
  assert.equal((await call('store','get',{namespace:'families',key:'foreign'}))[1].value.revoked,false);
  await call('store','insert',{namespace:'families',key:'grant-a',value:{subject:'alice'}});await call('store','insert',{namespace:'families',key:'grant-b',value:{subject:'bob'}});await call('store','insert',{namespace:'families',key:'grant-c',value:{subject:'alice'}});
  const page=(await call('store','list',{namespace:'families',subject:'alice',limit:1}))[1];assert.deepEqual(page.items.map(x=>x.key),['grant-a']);assert.equal(page.truncated,true);assert.equal(page.nextCursor,'grant-a');page.items[0].value.subject='mutation';
  const next=(await call('store','list',{namespace:'families',subject:'alice',limit:1,cursor:page.nextCursor}))[1];assert.deepEqual(next.items.map(x=>x.key),['grant-c']);assert.equal(next.truncated,false);assert.equal(next.nextCursor,'');
  assert.equal((await call('store','get',{namespace:'families',key:'grant-a'}))[1].value.subject,'alice');await assert.rejects(call('store','list',{namespace:'clients',subject:'alice',limit:1}),/subject-scoped/);

  a.documents.set('https://fixture.example/doc',{status:200,body:{redirect_uris:['https://rp.example/callback']}});
  const doc=await call('http','http.document',{url:'https://fixture.example/doc'});doc[1].body.redirect_uris.push('mutation');
  assert.equal(a.documents.get('https://fixture.example/doc').body.redirect_uris.length,1);
  await call('http','http.request-object',{url:'https://fixture.example/doc'});
  assert.deepEqual(await call('http','http.document.forget',{url:'https://fixture.example/doc',clientPolicy:{profile:'oauth21',scopes:'mcp:read',mcpRedirectPolicy:false}}),['http.document.forget.ok',{}]);
  // http.uris (RFC 3986, RFC 6454): components by name, a list element by element, a map member by member; null for what is no absolute URI.
  {const {uris}=(await call('http','http.uris',{uris:{one:'HTTPS://Example.COM:8443/a?code=1#f',list:['http://127.0.0.1:5000/cb','not a uri'],links:{client_uri:'https://example.com/'}}}))[1];
  assert.deepEqual([uris.one.scheme,uris.one.host,uris.one.port,uris.one.path,uris.one.fragment,uris.one.origin],['https','example.com','8443','/a','f','https://example.com:8443']);
  assert.deepEqual(uris.one.queryNames,['code']);
  assert.deepEqual([uris.list[0].loopback,uris.list[0].withoutPort,uris.list[1]],[true,'http://127.0.0.1/cb',null]);
  assert.equal(uris.links.client_uri.origin,'https://example.com');
  assert.equal(uris.links.client_uri.query,null);}
  await assert.rejects(call('http','http.document',{url:'https://unconfigured.example/'}),MissingFixtureError);
  await assert.rejects(call('http','http.fetch',{url:'https://unconfigured.example/',method:'GET',form:{}}),MissingFixtureError);
  const verifier=a.random(),code=a.issueGoogleCode('nonce',{},hash(verifier));
  const request={url:'https://oauth2.googleapis.com/token',method:'POST',credentialRef:'google-client-secret',form:{grant_type:'authorization_code',client_id:'corpo-google-client.apps.googleusercontent.com',redirect_uri:'https://corpo.dev/login/google/callback',code,code_verifier:verifier}};
  const token=(await call('http','http.fetch',request))[1];assert.equal(token.status,200);assert.equal((await a.verifyJWT('google',token.body.id_token)).claims.auth_time,undefined);
  assert.equal((await call('http','http.fetch',request))[1].status,400);
  await call('http','http.response',{requestId:'r',status:200,headers:{},body:{ok:true}});
  await call('http','http.expired',{requestId:'expired'});
  const response=a.responses[0];response.body.ok=false;assert.equal(a.effects.find(e=>e.event==='http.response').data.body.ok,true);
  await call('audit','compatibility.applied',{profile:'legacy',role:'client',phase:'authorize',peer:'rp',classification:'policy-adjustment'});
  assert.equal(a.audit.length,1);await assert.rejects(a.perform('urn:corpo:audit','other',{},1),/Unknown deterministic effect/);
  const expected=Object.entries(deterministicEffects).flatMap(([type,events])=>events.map(event=>type.replace('urn:corpo:','')+':'+event));assert.deepEqual([...seen].sort(),expected.sort());
  const snapshot=JSON.stringify({responses:a.responses,effects:a.effects,transcript:a.transcript,records:[...a.records],keys:a.signingKeys.jwks()});a.close();return snapshot;
 }
 first=await exercise();assert.equal(await exercise(),first,'Same seed and events produce byte-identical transcripts');
 const other=new DeterministicAdapters({seed:'other'});assert.notEqual(other.random(),new DeterministicAdapters().random());
 let release,acknowledged=false;const pending=new Promise(resolve=>release=resolve),audit=new DeterministicAdapters({onAudit:()=>pending});
 const result=audit.perform('urn:corpo:audit','compatibility.applied',{},1).then(x=>{acknowledged=true;return x});await Promise.resolve();assert.equal(acknowledged,false);release();assert.deepEqual(await result,['compatibility.applied.ok',{}]);
 const failed=new DeterministicAdapters({onAudit:async()=>{throw Error('sink failed')}});await assert.rejects(failed.perform('urn:corpo:audit','compatibility.applied',{},1),/sink failed/);assert.equal(failed.audit.length,0);
}finally{globalThis.fetch=saved.fetch;Date.now=saved.now;Math.random=saved.random}
// Compare the stand-in manifest with every canonical request, not a duplicated list.
// The messages the canonical contracts declare (contracts/messages.xsd, compiled with sxml).
const messages=compileContracts(['contracts/messages.xsd']).messages.map(m=>({type:m.processor,event:m.event}));
const requests=messages.filter(m=>// Lab-only processors (a client's HTTP, a native client's device platform) have no deterministic adapter.
!['urn:corpo:client','urn:corpo:platform'].includes(m.type)&&!m.event.endsWith('.ok')&&m.event!=='error.communication'&&!['http.fetched','http.documented','authentication.started','authentication.completed','client.response'].includes(m.event));
assert.deepEqual(requests.map(m=>m.type+':'+m.event).sort(),Object.entries(deterministicEffects).flatMap(([t,events])=>events.map(e=>t+':'+e)).sort());
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();mkdirSync('evidence',{recursive:true});
writeFileSync('evidence/deterministic-processors.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'"><t:result scenario="deterministic-processors" engine="fixture-processors" status="passed" assertions="'+requests.length+'"/></t:results>');
console.log('Deterministic processors: '+requests.length+' canonical request effects across '+Object.keys(deterministicEffects).length+' processors; identical replay, isolated CAS, fail-closed HTTP, logical clock and awaited audit passed in '+Math.round(performance.now()-started)+' ms');
