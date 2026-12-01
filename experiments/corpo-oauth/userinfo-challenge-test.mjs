import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const runtime of ['tinyactors','xstate']){
 const app=await startServer({port:0,actorRuntime:runtime,authorizationProfile:'oidc-dynamic'});
 try{
  for(const [path,init] of [
   ['/userinfo',{}],
   ['/userinfo',{headers:{Authorization:'Basic dXNlcjpwYXNz'}}],
   ['/userinfo',{headers:{Authorization:'Bearer '}}],
   ['/userinfo?access_token=unsupported-query-token',{}],
   ['/userinfo',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'access_token='}],
  ]){
   const r=await fetch(app.origin+path,init);assert.equal(r.status,401);assert.equal(r.headers.get('WWW-Authenticate'),'Bearer realm="corpo"');assert.deepEqual(await r.json(),{});
  }
  for(const init of [{headers:{Authorization:'Bearer invalid-token'}},{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'access_token=invalid-token'}]){
   const r=await fetch(app.origin+'/userinfo',init);assert.equal(r.status,401);assert.equal(r.headers.get('WWW-Authenticate'),'Bearer error="invalid_token"');assert.deepEqual(await r.json(),{error:'invalid_token'});
  }
  const now=app.adapters.now(),claims={iss:app.origin,aud:app.origin+'/mcp',sub:'userinfo-user',client_id:'userinfo-client',iat:now,exp:now+300,jti:'userinfo-token',sid:'userinfo-family',scope:'openid'};
  await app.adapters.perform('urn:corpo:store','put',{namespace:'families',key:claims.sid,value:{revoked:false}},0);
  const valid=await fetch(app.origin+'/userinfo',{headers:{Authorization:'Bearer '+app.adapters.jwt('corpo',claims,'at+jwt')}});assert.equal(valid.status,200);assert.deepEqual(await valid.json(),{sub:'userinfo-user'});
  const token=app.adapters.jwt('corpo',claims,'at+jwt');
  for(const body of [new URLSearchParams({access_token:token,extra:'a&b=c'}).toString(),new URLSearchParams({extra:'a&b=c',access_token:token}).toString()]){
   const r=await fetch(app.origin+'/userinfo',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});
   assert.equal(r.status,200);assert.deepEqual(await r.json(),{sub:'userinfo-user'});
  }
  // Encoded delimiters belong to a value; they must never become another parameter.
  for(const body of ['access_token='+encodeURIComponent(token+'&extra=value'),'extra='+encodeURIComponent('x&access_token='+token)]){
   const r=await fetch(app.origin+'/userinfo',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});
   assert.equal(r.status,401);
  }
  const duplicate=await fetch(app.origin+'/userinfo',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams([['access_token',token],['access_token','other']])});
  assert.equal(duplicate.status,400);assert.deepEqual(await duplicate.json(),{error:'invalid_request'});
  for(const scenario of ['userinfo-no-credentials','userinfo-invalid-credentials','userinfo-form-separation'])results.push({scenario,engine:runtime==='tinyactors'?'tinyactors-embedded':'xstate',profile:'oidc-dynamic'});
  console.log(runtime+': UserInfo missing versus invalid credentials passed');
 }finally{await app.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/userinfo-challenge.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
