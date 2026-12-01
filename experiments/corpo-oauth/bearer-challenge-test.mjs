import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const allowed=/^[\x20-\x21\x23-\x5b\x5d-\x7e]*$/;
function challenge(response){
 const header=response.headers.get('WWW-Authenticate');assert.ok(header?.startsWith('Bearer '));
 const tail=header.slice(7),matches=[...tail.matchAll(/(?:^|,\s*)([a-z_]+)="([^"]*)"/g)];
 assert.equal(matches.map(m=>m[0]).join(''),tail,'Every challenge parameter is well formed');
 const fields=Object.fromEntries(matches.map(m=>[m[1],m[2]]));assert.equal(Object.keys(fields).length,matches.length);
 for(const name of ['scope','error','error_description'])if(fields[name]!==undefined)assert.match(fields[name],allowed,name);
 assert.equal(fields.error_uri,undefined,'URI diagnostics are not offered by this profile');return fields;
}
function assertRealm(response,expected){
 const fields=challenge(response),header=response.headers.get('WWW-Authenticate');
 const occurrences=[...header.matchAll(/(?:^Bearer |,\s*)realm=/gi)].length;
 assert.equal(occurrences,expected,'Realm appears at most once in the actual HTTP challenge');
 if(expected===1)assert.equal(fields.realm,'corpo');else assert.equal(fields.realm,undefined);
 return fields;
}
function assertRequiredScope(response,required){
 const fields=challenge(response),header=response.headers.get('WWW-Authenticate');
 assert.equal([...header.matchAll(/(?:^Bearer |,\s*)scope=/gi)].length,1,'Required scope appears exactly once in the HTTP challenge');
 assert.equal(fields.error,'insufficient_scope');assert.equal(fields.scope,required);
 return fields.scope;
}
async function assertErrorChallenge(response,status,error){
 assert.equal(response.status,status);const fields=challenge(response),header=response.headers.get('WWW-Authenticate');
 assert.equal([...header.matchAll(/(?:^Bearer |,\s*)error=/gi)].length,1,'Authentication error appears exactly once in the HTTP challenge');
 assert.equal(fields.error,error);assert.equal(fields.error_description,undefined);assert.equal(fields.error_uri,undefined);
 const body=await response.json();assert.equal(body.error,error);return body;
}
for(const runtime of ['tinyactors','xstate'])for(const profile of ['oauth21','oidc-dynamic']){
 const app=await startServer({port:0,actorRuntime:runtime,authorizationProfile:profile});
 try{
  const request=async token=>fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',...(token===undefined?{}:{Authorization:'Bearer '+token})},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}})});
  // Force real chart output before spawn returns its actor ID to the bridge.
  const spawn=app.host.spawn.bind(app.host);
  app.host.spawn=async(...args)=>{const actor=await spawn(...args);await app.host.idle();return actor;};
  try{
   const immediate=await fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'ping'}),signal:AbortSignal.timeout(2000)});
   assert.equal(immediate.status,401);assertRealm(immediate,0);assert.deepEqual(await immediate.json(),{});
  }finally{app.host.spawn=spawn;}
  for(const token of [undefined,'bad"token','bad\\token','bad,token','bad\xe9token','bad", realm="attacker", realm="another']){const r=await request(token);assert.equal(r.status,401);assertRealm(r,0)}
  const now=app.adapters.now(),claims={iss:app.origin,aud:app.origin+'/mcp',sub:'challenge-user',client_id:'challenge-client',iat:now,exp:now+300,jti:'challenge-token',sid:'challenge-family',scope:'other \u96ea'};
  await app.adapters.perform('urn:corpo:store','put',{namespace:'families',key:claims.sid,value:{revoked:false}},0);
  const endpoints=[{request,scope:'mcp:read'}];
  if(profile==='oidc-dynamic')endpoints.push({request:token=>fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer '+token}}),scope:'openid'});
  for(const endpoint of endpoints){
   const validClaims={...claims,scope:endpoint.scope};
   const invalidTokens=['malformed.jwt',app.adapters.jwt('corpo',validClaims,'JWT'),'bad", error="attacker", error="another"','bad", error_description="attacker", error_description="another"','bad", error_uri="https://attacker.example", error_uri="https://another.example"'];
   for(const token of invalidTokens)await assertErrorChallenge(await endpoint.request(token),401,'invalid_token');
   await assertErrorChallenge(await endpoint.request(app.adapters.jwt('corpo',{...claims,scope:'ungranted'},'at+jwt')),403,'insufficient_scope');
   const granted=await endpoint.request(app.adapters.jwt('corpo',validClaims,'at+jwt'));assert.equal(granted.status,200);assert.equal(granted.headers.get('WWW-Authenticate'),null);assert.equal((await granted.json()).error,undefined);
  }
  const r=await request(app.adapters.jwt('corpo',claims,'at+jwt'));assert.equal(r.status,403);const fields=assertRealm(r,0);assert.equal(fields.scope,'mcp:read');assert.equal(fields.error,'insufficient_scope');
  for(const scope of ['MCP:READ','mcp:read-extra','bad", scope="attacker", scope="another']){
   const denied=await request(app.adapters.jwt('corpo',{...claims,scope},'at+jwt'));assert.equal(denied.status,403);
   const required=assertRequiredScope(denied,'mcp:read');
   const granted=await request(app.adapters.jwt('corpo',{...claims,scope:required},'at+jwt'));assert.equal(granted.status,200);assert.equal((await granted.json()).result.content[0].text,claims.sub);
  }
  if(profile==='oidc-dynamic'){
   for(const scope of ['OPENID','openid-extra','bad", scope="attacker", scope="another']){
    const denied=await fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer '+app.adapters.jwt('corpo',{...claims,scope},'at+jwt')}});assert.equal(denied.status,403);
    const required=assertRequiredScope(denied,'openid');
    const granted=await fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer '+app.adapters.jwt('corpo',{...claims,scope:required},'at+jwt')}});assert.equal(granted.status,200);assert.deepEqual(await granted.json(),{sub:claims.sub});
   }
   const missing=await fetch(app.origin+'/userinfo');assert.equal(missing.status,401);assertRealm(missing,1);
   for(const token of ['invalid','bad\", realm=\"attacker\", realm=\"another']){
    const response=await fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer '+token}});assert.equal(response.status,401);assertRealm(response,0);
   }
   const invalid=await fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer bad"token'}});assert.equal(invalid.status,401);assertRealm(invalid,0);
   const denied=await fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer '+app.adapters.jwt('corpo',{...claims,scope:'mcp:read'},'at+jwt')}});assert.equal(denied.status,403);assert.equal(assertRealm(denied,0).scope,'openid');
  }
  for(const scenario of ['bearer-challenge-characters','bearer-challenge-realm','bearer-challenge-scope','bearer-challenge-errors','http-immediate-actor-response'])results.push({scenario,engine:runtime==='tinyactors'?'tinyactors-embedded':'xstate',profile});
  console.log(runtime+'/'+profile+': Bearer challenge character constraints passed');
 }finally{await app.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/bearer-challenge.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
