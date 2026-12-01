import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {startServer} from './server.mjs';
import {hash} from './adapters.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const turn=()=>new Promise(resolve=>setImmediate(resolve));
async function bounded(p){let timer;try{return await Promise.race([p,new Promise((_,reject)=>{timer=setTimeout(()=>reject(Error('HTTP lifecycle did not progress')),2500)})]);}finally{clearTimeout(timer)}}
for(const runtime of ['tinyactors','xstate'])for(const profile of ['oauth21','oidc-dynamic']){
 const app=await startServer({port:0,actorRuntime:runtime,authorizationProfile:profile});
 try{
  const post=(path,body,options={})=>fetch(app.origin+path,{method:'POST',headers:{'Content-Type':'application/json',...options.headers},body:JSON.stringify(body),...options});
  assert.equal((await bounded(post('/mcp',{id:1,method:'ping'}))).status,401);
  await turn();await app.host.idle();assert.ok(!(await app.host.inspect()).some(x=>x.chart==='resource'),'Completed HTTP endpoint actors are released');
  const originalSpawn=app.host.spawn.bind(app.host);let release,arrive,spawned;
  const gate=new Promise(resolve=>{release=resolve}),arrived=new Promise(resolve=>{arrive=resolve}),abort=new AbortController();
  app.host.spawn=async(...args)=>{spawned=await originalSpawn(...args);arrive();await gate;return spawned};
  const abandoned=post('/mcp',{id:2,method:'ping'},{signal:abort.signal});abandoned.catch(()=>{});
  try{await bounded(arrived);abort.abort();await assert.rejects(abandoned);release();await turn();await app.host.idle();await turn();assert.ok(!(await app.host.inspect()).some(x=>String(x.session)===String(spawned)),'Aborted pre-spawn HTTP waits cannot orphan actors');}finally{release();app.host.spawn=originalSpawn;}
  const originalPerform=app.adapters.perform.bind(app.adapters);let received,finish,cancelled;
  const cancelledIO=new Promise(resolve=>{cancelled=resolve}),pending=new Promise(resolve=>{received=resolve}),hold=new Promise(resolve=>{finish=resolve});const abortIO=new AbortController();
  app.adapters.perform=async(type,event,data,session,context)=>{if(type==='urn:corpo:crypto'&&event==='random'){context.signal.addEventListener('abort',cancelled,{once:true});received();await hold;}return originalPerform(type,event,data,session,context)};
  const request=post('/register',{redirect_uris:['https://client.example/callback']},{signal:abortIO.signal});request.catch(()=>{});
  try{await bounded(pending);abortIO.abort();await assert.rejects(request);await bounded(cancelledIO);await app.host.idle();assert.ok(!(await app.host.inspect()).some(x=>x.chart==='register'),'Disconnect stops a workflow with an outstanding processor');finish();await turn();await app.host.settle({timeoutMs:1500});assert.equal(app.adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace='clients'").get().n,0,'A late entropy completion cannot persist a client');}finally{finish();app.adapters.perform=originalPerform;}
  const now=app.adapters.now(),cookie='corpo_browser=owner-http-session';
  await app.adapters.perform('urn:corpo:store','put',{namespace:'sessions',key:'owner-http-session',value:{id:'epoch',subject:'owner-http',expires:now+3600}},'owner-http-setup');
  for(const [key,subject] of [['my-grant','owner-http'],['private-grant','someone-else']])await app.adapters.perform('urn:corpo:store','put',{namespace:'families',key,value:{subject,client_id:'application-'+key,resource:app.origin+'/mcp',scope:'mcp:read',revoked:false,expires:now+3600}},'owner-http-setup');
  const page=await fetch(app.origin+'/grants',{headers:{Cookie:cookie}}),html=await page.text();assert.equal(page.status,200);assert.ok(html.includes('application-my-grant'));assert.ok(!html.includes('private-grant'));const csrf=html.match(/name="csrf" value="([^"]+)"/)[1];
  const revoke=await fetch(app.origin+'/grants/revoke',{method:'POST',redirect:'manual',headers:{Cookie:cookie,'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({family:'my-grant',csrf})});assert.equal(revoke.status,303);assert.equal(revoke.headers.get('Location'),'/grants');
  const own=(await app.adapters.perform('urn:corpo:store','get',{namespace:'families',key:'my-grant'},'owner-http-inspection'))[1];assert.equal(own.value.revoked,true);
  const long=await globalThis.fetch(app.origin+'/.well-known/oauth-authorization-server?padding='+'x'.repeat(8100));assert.equal(long.status,200,'HTTP processor supports an 8000-octet request line');
  const registered=await post('/register',{redirect_uris:['https://callback-client.example/return'],token_endpoint_auth_method:'none',grant_types:['authorization_code']});assert.equal(registered.status,201);const client=await registered.json(),browser='corpo_browser=callback-browser';
  const initial=await globalThis.fetch(app.origin+'/authorize?'+new URLSearchParams({client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',prompt:'consent',state:'client-state'}),{redirect:'manual',headers:{Cookie:browser}});assert.equal(initial.status,302);
  const mock=await globalThis.fetch(initial.headers.get('location'),{redirect:'manual',headers:{Cookie:browser}}),upstreamCallback=new URL(mock.headers.get('location'));
  const callback=await globalThis.fetch(upstreamCallback,{redirect:'manual',headers:{Cookie:browser}});assert.equal(callback.status,303,'Credential-bearing callback is replaced by a clean URL before HTML');const clean=new URL(callback.headers.get('location'),app.origin);assert.equal(clean.pathname,'/continue');assert.equal(clean.searchParams.has('code'),false);assert.equal(clean.searchParams.has('state'),false);
  assert.equal((await globalThis.fetch(clean,{headers:{Cookie:'corpo_browser=someone-else'}})).status,403,'Cleanup page remains browser-bound');
  const consent=await globalThis.fetch(clean,{headers:{Cookie:browser}}),consentHTML=await consent.text();assert.equal(consent.status,200);assert.ok(consentHTML.includes('name="csrf"'));assert.ok(!consentHTML.includes(upstreamCallback.searchParams.get('code')));assert.equal(consent.headers.get('referrer-policy'),'no-referrer');
  const flow=consentHTML.match(/name="flow" value="([^"]+)"/)[1],consentCSRF=consentHTML.match(/name="csrf" value="([^"]+)"/)[1];await globalThis.fetch(app.origin+'/consent',{method:'POST',redirect:'manual',headers:{Cookie:browser,'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow,csrf:consentCSRF,approve:'no'})});
  results.push({engine:runtime==='tinyactors'?'tinyactors-embedded':'xstate',profile});console.log(runtime+'/'+profile+': HTTP completion/disconnect cancellation, late replies and owner UI passed');
 }finally{await app.close();await app.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/http-lifecycle.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="http-request-lifecycle" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
