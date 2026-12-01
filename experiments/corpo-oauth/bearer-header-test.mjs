import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {bearerToken} from './transport.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const runtime of ['tinyactors','xstate'])for(const profile of ['oauth21','oidc-dynamic']){
 const app=await startServer({port:0,actorRuntime:runtime,authorizationProfile:profile});
 try{
  const now=app.adapters.now(),claims={iss:app.origin,aud:app.origin+'/mcp',sub:'header-user',client_id:'header-client',iat:now,exp:now+300,jti:'header-token',sid:'header-family',scope:profile==='oidc-dynamic'?'openid mcp:read':'mcp:read'};
  await app.adapters.perform('urn:corpo:store','put',{namespace:'families',key:claims.sid,value:{revoked:false}},0);
  const token=app.adapters.jwt('corpo',claims,'at+jwt');
  const request=async(header)=>fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',...(header===undefined?{}:{Authorization:header})},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}})});
  for(const scheme of ['Bearer','bearer','BEARER','bEaReR']){
   assert.equal(bearerToken(scheme+' '+token),token);
   const r=await request(scheme+' '+token);assert.equal(r.status,200);assert.equal((await r.json()).result.content[0].text,'header-user');
   if(profile==='oidc-dynamic'){const info=await fetch(app.origin+'/userinfo',{headers:{Authorization:scheme+' '+token}});assert.equal(info.status,200);assert.equal((await info.json()).sub,'header-user')}
  }
  assert.equal((await request('bearer    '+token)).status,200);
  for(const header of [undefined,'Bearer','BearerX '+token,'Basic '+token,'Bearer '+token.toLowerCase()])assert.equal((await request(header)).status,401);
  const resources=[['/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+token},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}})}]];
  if(profile==='oidc-dynamic')resources.push(['/userinfo',{headers:{Authorization:'Bearer '+token}}]);
  for(const [path,init] of resources){
   for(const query of ['?access_token=other','?access_token=','?access_token=one&access_token=two']){
    const r=await fetch(app.origin+path+query,init);assert.equal(r.status,400);assert.deepEqual(await r.json(),{error:'invalid_request'});
   }
   const {Authorization,...headers}=init.headers;
   const duplicate=await fetch(app.origin+path+'?access_token=one&access_token=two',{...init,headers});
   assert.equal(duplicate.status,400);assert.deepEqual(await duplicate.json(),{error:'invalid_request'});
  }
  if(profile==='oidc-dynamic'){
   for(const value of [token,'']){
    const r=await fetch(app.origin+'/userinfo',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded',Authorization:'Bearer '+token},body:new URLSearchParams({access_token:value})});
    assert.equal(r.status,400);assert.deepEqual(await r.json(),{error:'invalid_request'});
   }
   for(const headers of [{'Content-Type':'application/x-www-form-urlencoded'},{'Content-Type':'application/x-www-form-urlencoded',Authorization:'Bearer '+token}]){
    const r=await fetch(app.origin+'/userinfo?access_token=other',{method:'POST',headers,body:new URLSearchParams({access_token:token})});
    assert.equal(r.status,400);assert.deepEqual(await r.json(),{error:'invalid_request'});
   }
  }
  for(const scenario of ['bearer-scheme-cases','bearer-spacing','bearer-token-integrity','bearer-ambiguous-transports'])results.push({scenario,engine:runtime==='tinyactors'?'tinyactors-embedded':'xstate',profile});
  console.log(runtime+'/'+profile+': Bearer header HTTP checks passed');
 }finally{await app.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/bearer-header.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
