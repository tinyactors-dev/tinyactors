import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {hash} from './testing/deterministic-adapters.mjs';
import {sxmlPath} from './toolchain.mjs';
const source='scenarios/introspection-http.xml';execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+source,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const runtime of ['tinyactors','xstate']){
 const app=await startServer({port:0,actorRuntime:runtime,authorizationProfile:profile}),checks=[],foreign='https://foreign.example';let cookie='';
 const check=(name,ok)=>{assert.ok(ok,profile+' / '+runtime+' / '+name);checks.push(name)};
 const basic=c=>'Basic '+Buffer.from(c.client_id+':'+c.client_secret).toString('base64');
 async function request(path,{headers={},...options}={}){
  const response=await fetch(path.startsWith('http')?path:app.origin+path,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...headers}});
  if(response.headers.has('set-cookie'))cookie=response.headers.get('set-cookie').split(';')[0];
  const text=await response.text();return{status:response.status,headers:response.headers,text,body:response.headers.get('content-type')?.includes('application/json')?JSON.parse(text):null};
 }
 const post=(path,client,body,headers={})=>request(path,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded',Authorization:basic(client),...headers},body:new URLSearchParams(body)});
 async function register(){const r=await request('/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({client_name:'HTTP privacy fixture',redirect_uris:['https://rp.example/callback'],grant_types:['authorization_code','refresh_token'],token_endpoint_auth_method:'client_secret_basic'})});assert.equal(r.status,201);return r.body}
 try{
  const client=await register(),other=await register(),verifier='v'.repeat(43),scope=profile==='oauth21'?'mcp:read':'openid mcp:read';
  let r=await request('/authorize?'+new URLSearchParams({client_id:client.client_id,redirect_uri:'https://rp.example/callback',response_type:'code',scope,resource:app.origin+'/mcp',code_challenge:hash(verifier),code_challenge_method:'S256',nonce:'http-nonce',state:'http-state'}));assert.equal(r.status,302);
  r=await request(r.headers.get('location'));assert.equal(r.status,302);r=await request(r.headers.get('location'));assert.equal(r.status,200);
  const flow=r.text.match(/name="flow" value="([^"]+)"/)[1],csrf=r.text.match(/name="csrf" value="([^"]+)"/)[1];
  r=await request('/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow,csrf,approve:'yes'})});assert.equal(r.status,302);
  const code=new URL(r.headers.get('location')).searchParams.get('code'),tokens=await post('/token',client,{grant_type:'authorization_code',code,redirect_uri:'https://rp.example/callback',code_verifier:verifier});assert.equal(tokens.status,200);const token=tokens.body.access_token;
  const withoutGrant=await post('/introspect',client,{token});assert.equal(withoutGrant.status,200);assert.deepEqual(withoutGrant.body,{active:false});
  app.authorizeIntrospection(client.client_id);
  check('HTTP token ownership alone does not authorize introspection',true);
  const active=await post('/introspect',client,{token});assert.equal(active.status,200);assert.equal(active.body.active,true);assert.match(active.body.sub,/^user_/);assert.notEqual(active.body.sub,'google-user-123');assert.notEqual(active.body.sub,client.client_id);
  for(const field of ['username','iat','nbf','jti'])assert.equal(Object.hasOwn(active.body,field),false);
  assert.deepEqual(Object.keys(active.body).sort(),['active','aud','client_id','exp','iss','scope','sub','token_type'].sort());
  check('Active HTTP introspection omits optional username iat nbf and jti without disclosing credentials',true);
  const noCache=r=>r.headers.get('cache-control')==='no-store'&&r.headers.get('pragma')==='no-cache';assert.ok(noCache(active));
  for(const value of [token,tokens.body.refresh_token,'unknown-http-token']){const restricted=await post('/introspect',other,{token:value});assert.equal(restricted.status,200);assert.deepEqual(restricted.body,{active:false});assert.ok(noCache(restricted));assert.equal(restricted.text.includes(client.client_secret),false)}
  check('Introspection uses opaque local subjects and withholds all token claims from another client',true);
  app.authorizeIntrospection(other.client_id);
  const resourceView=await post('/introspect',other,{token});assert.equal(resourceView.status,200);assert.equal(resourceView.body.active,true);assert.equal(resourceView.body.client_id,client.client_id);assert.equal(resourceView.body.aud,app.origin+'/mcp');
  const originalClaims=(await app.adapters.verifyJWT('corpo',token)).claims,foreignToken=app.adapters.jwt('corpo',{...originalClaims,aud:'https://other.example/mcp'},'at+jwt');
  assert.deepEqual((await post('/introspect',other,{token:foreignToken})).body,{active:false});
  check('HTTP trusted resource callers can inspect other client tokens only at the configured audience',true);

  const get=await request('/introspect?token='+encodeURIComponent(token),{headers:{Authorization:basic(client)}});assert.equal(get.status,405);assert.equal(get.headers.get('allow'),'POST');assert.equal(get.text.includes(token),false);
  const accepted=await post('/introspect',client,{token});assert.equal(accepted.status,200);assert.equal(accepted.body.active,true);
  check('Introspection rejects GET including token query parameters and accepts form encoded POST',true);
  const preflight=await request('/revoke',{method:'OPTIONS',headers:{Origin:foreign,'Access-Control-Request-Method':'POST','Access-Control-Request-Headers':'Authorization, Content-Type'}});assert.equal(preflight.status,204);assert.equal(preflight.headers.get('access-control-allow-origin'),'*');assert.match(preflight.headers.get('access-control-allow-methods'),/POST/);assert.match(preflight.headers.get('access-control-allow-headers'),/Authorization/);assert.equal(preflight.headers.has('access-control-allow-credentials'),false);
  const revoke=await post('/revoke',client,{token:tokens.body.refresh_token},{Origin:foreign});assert.equal(revoke.status,200);assert.equal(revoke.text,'');assert.equal(revoke.headers.get('access-control-allow-origin'),'*');assert.ok(noCache(revoke));
  check('Revocation supports cross origin POST with explicit Authorization header and successful preflight',true);
  for(const value of [token,tokens.body.refresh_token]){const inactive=await post('/introspect',client,{token:value});assert.equal(inactive.status,200);assert.deepEqual(inactive.body,{active:false});assert.ok(noCache(inactive))}
  check('Revocation is immediately visible to a new introspection request and responses forbid caching',true);
  const jsonp=await request('/revoke?token=unknown&callback=attacker.callback');assert.equal(jsonp.status,405);assert.equal(jsonp.headers.get('allow'),'POST');assert.equal(jsonp.text.includes('attacker.callback'),false);assert.equal(jsonp.headers.get('content-type')?.includes('javascript'),false);
  check('Optional JSONP callback support is absent and GET revocation never emits executable callback content',true);
  const extra=await post('/introspect',client,{token:'unrecognized-token',client_ip:'192.0.2.3'});assert.equal(extra.status,200);assert.deepEqual(extra.body,{active:false});
  check('Unknown tokens remain inactive when optional extra query context is supplied',true);
  const metadata=await request('/.well-known/oauth-authorization-server');assert.equal(metadata.body.introspection_endpoint,app.origin+'/introspect');assert.equal(metadata.body.revocation_endpoint,app.origin+'/revoke');
  check('Loopback HTTP fixtures do not establish production endpoint TLS or certificate validation',new URL(app.origin).protocol==='http:');
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared check '+name);
  results.push({engine:runtime==='tinyactors'?'tinyactors-embedded':'xstate',profile});console.log(profile+' / '+runtime+': '+checks.length+' HTTP introspection and revocation checks passed');
 }finally{await app.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during validation');
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');writeFileSync('evidence/introspection-http.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
