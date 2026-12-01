import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync,writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {sxmlPath} from './toolchain.mjs';
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/discovery-policy.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const foreign='https://client.example',rpc=JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami',arguments:{}}});
for(const actorRuntime of ['tinyactors','xstate'])for(const profile of ['oauth21','oidc-dynamic']){
 const app=await startServer({port:0,actorRuntime,authorizationProfile:profile}),checks=[];
 const check=(name,value)=>{assert.ok(value,actorRuntime+' / '+profile+': '+name);checks.push(name)};
 const call=(token,path='/mcp')=>fetch(app.origin+path,{method:'POST',headers:{'Content-Type':'application/json',...(token===undefined?{}:{Authorization:'Bearer '+token})},body:rpc});
 try{
  const resource=app.origin+'/mcp',metadataURL=app.origin+'/.well-known/oauth-protected-resource/mcp';
  const response=await fetch(metadataURL,{headers:{Origin:foreign}}),metadata=await response.json();
  check('Protected metadata uses the registered default well-known suffix before the resource path',new URL(metadataURL).pathname==='/.well-known/oauth-protected-resource'+new URL(resource).pathname&&response.status===200);
  check('Protected metadata is a JSON object returned with HTTP 200 and application/json',response.status===200&&response.headers.get('content-type')==='application/json'&&metadata!==null&&typeof metadata==='object'&&!Array.isArray(metadata));
  check('Protected metadata identifies exactly this MCP resource and authorization server',metadata.resource===resource&&JSON.stringify(metadata.authorization_servers)===JSON.stringify([app.origin]));
  check('Protected metadata array values are nonempty and disclose only supported resource scope and bearer placement',JSON.stringify(metadata.scopes_supported)==='["mcp:read"]'&&JSON.stringify(metadata.bearer_methods_supported)==='["header"]'&&Object.values(metadata).every(v=>!Array.isArray(v)||v.length>0)&&JSON.stringify(Object.keys(metadata).sort())===JSON.stringify(['resource','authorization_servers','scopes_supported','bearer_methods_supported'].sort()));
  check('Protected metadata permits browser GET without credentialed CORS',response.headers.get('access-control-allow-origin')==='*'&&!response.headers.has('access-control-allow-credentials'));
  const preflight=await fetch(metadataURL,{method:'OPTIONS',headers:{Origin:foreign,'Access-Control-Request-Method':'GET'}});
  check('Protected metadata preflight permits the same browser GET',preflight.status===204&&preflight.headers.get('access-control-allow-origin')==='*'&&preflight.headers.get('access-control-allow-methods').split(/,\s*/).includes('GET'));
  for(const path of ['/.well-known/oauth-protected-resource','/mcp/.well-known/oauth-protected-resource','/.well-known/oauth-protected-resource/other'])assert.equal((await fetch(app.origin+path)).status,404);
  check('Other resource paths are not presented as this resource metadata',true);
  const issuer=metadata.authorization_servers[0],as=await fetch(issuer+'/.well-known/oauth-authorization-server'),asMetadata=await as.json();
  check('Protected resource authorization server list leads to issuer-matched RFC8414 metadata',as.status===200&&asMetadata.issuer===issuer&&asMetadata.authorization_endpoint===issuer+'/authorize'&&asMetadata.token_endpoint===issuer+'/token'&&asMetadata.code_challenge_methods_supported.includes('S256'));
  const discovery=await fetch(issuer+'/.well-known/openid-configuration');
  check('OpenID discovery is available only for the advertised Dynamic provider',profile==='oidc-dynamic'?discovery.status===200&&(await discovery.json()).issuer===issuer:discovery.status===404);
  const now=Math.floor(Date.now()/1000),claims={iss:app.origin,aud:resource,sub:'discovery-subject',client_id:'discovery-client',jti:'discovery-jti',sid:'discovery-family',iat:now,exp:now+300,scope:'mcp:read'};
  app.adapters.db.prepare('INSERT INTO records(namespace,key,version,value) VALUES(?,?,1,?)').run('families',claims.sid,JSON.stringify({revoked:false}));
  const valid=app.adapters.jwt('corpo',claims,'at+jwt');assert.equal((await call(valid)).status,200);
  check('Header bearer placement advertised by protected metadata accepts a valid resource token',true);
  const invalid=[undefined,'not-a-jwt',app.adapters.jwt('corpo',{...claims,exp:now-1},'at+jwt'),app.adapters.jwt('corpo',{...claims,iss:'https://other.example'},'at+jwt'),app.adapters.jwt('corpo',{...claims,aud:'https://other.example/mcp'},'at+jwt')];
  for(const token of invalid){
   const rejected=await call(token);assert.equal(rejected.status,401);const challenge=rejected.headers.get('www-authenticate');assert.ok(challenge?.startsWith('Bearer '));
   const target=challenge.match(/resource_metadata="([^"]+)"/);assert.ok(target);assert.equal(target[1],metadataURL);assert.ok(challenge.includes('scope="mcp:read"'));assert.equal(rejected.headers.get('cache-control'),'no-store');
   const described=await fetch(target[1]);assert.equal(described.status,200);assert.equal((await described.json()).resource,resource);
  }
  check('Every missing malformed expired wrong-issuer and wrong-audience 401 supplies a retrievable resource_metadata challenge',true);
  assert.equal((await call(undefined,'/mcp?access_token='+encodeURIComponent(valid))).status,401);
  const bodyToken=await fetch(resource,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({...JSON.parse(rpc),access_token:valid})});assert.equal(bodyToken.status,401);
  check('Nonheader token placement is not accepted by the header-only MCP resource',true);
  const insufficient=await call(app.adapters.jwt('corpo',{...claims,scope:''},'at+jwt'));
  check('Runtime insufficient scope responds with 403 and the required scope',insufficient.status===403&&insufficient.headers.get('www-authenticate')==='Bearer error="insufficient_scope", scope="mcp:read"'&&(await insufficient.json()).error==='insufficient_scope');
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing discovery assertion '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared discovery assertion '+name);
  results.push({engine:actorRuntime==='tinyactors'?'tinyactors-embedded':'xstate',profile,checks});
  console.log(actorRuntime+' / '+profile+': '+checks.length+' HTTP discovery checks passed');
 }finally{await app.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/discovery-policy.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
