import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {hash,random} from './adapters.mjs';
import {sxmlPath} from './toolchain.mjs';
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/mcp-policy.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const actorRuntime of ['tinyactors','xstate'])for(const profile of ['oauth21','oidc-dynamic']){
 const app=await startServer({port:0,actorRuntime,authorizationProfile:profile,mcpRedirectPolicy:true}),checks=[];let cookie='';
 const check=(name,value)=>{assert.ok(value,actorRuntime+' / '+profile+': '+name);checks.push(name)};
 const browse=async(url,options={})=>{const r=await fetch(url,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...options.headers}});if(r.headers.has('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0];return r};
 try{
  const metadataResponse=await fetch(app.origin+'/.well-known/oauth-authorization-server'),metadata=await metadataResponse.json();
  check('MCP authorization server provides issuer-matched RFC8414 discovery',metadataResponse.status===200&&metadata.issuer===app.origin&&metadata.authorization_endpoint===app.origin+'/authorize'&&metadata.token_endpoint===app.origin+'/token'&&JSON.stringify(metadata.code_challenge_methods_supported)==='["S256"]');
  const discovery=await fetch(app.origin+'/.well-known/openid-configuration');
  check('Dynamic provider exposes the optional OpenID discovery alternative',profile==='oidc-dynamic'?discovery.status===200&&(await discovery.json()).issuer===metadata.issuer:discovery.status===404);
  const registered=[];
  for(const method of ['none','client_secret_basic','client_secret_post']){
   const response=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://first.example/cb','https://second.example/finish?tenant=one&other=two'],client_name:'<img src=x onerror="attack()"> Example',client_uri:'https://brand.example/about',policy_uri:'https://privacy.example/policy',tos_uri:'https://terms.example/terms',token_endpoint_auth_method:method,grant_types:['authorization_code']})});assert.equal(response.status,201);const client=await response.json();assert.equal(client.token_endpoint_auth_method,method);registered.push(client);
  }
  check('Advertised Dynamic Client Registration supports public Basic and POST clients',metadata.registration_endpoint===app.origin+'/register'&&registered.length===3);

  const native=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['com.example.app:/callback'],application_type:'native',token_endpoint_auth_method:'none',grant_types:['authorization_code']})});
  check('MCP rejects custom-scheme redirects while its general OAuth policy remains separate',native.status===400&&(await native.json()).error==='invalid_redirect_uri');
  for(const redirect of ['http://localhost:45123/callback','http://127.0.0.1:45123/callback','http://[::1]:45123/callback']){const response=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:[redirect],application_type:'native',token_endpoint_auth_method:'none'})});assert.equal(response.status,201);}
  check('MCP accepts typed native loopback redirects without opening custom schemes',true);

  const client=registered[0],request={client_id:client.client_id,redirect_uri:client.redirect_uris[1],response_type:'code',scope:'mcp:read',code_challenge:hash(random()),code_challenge_method:'S256',prompt:'consent',state:random()};
  let consent=await browse(metadata.authorization_endpoint+'?'+new URLSearchParams(request));for(let hop=0;consent.status===302&&hop<4;hop++)consent=await browse(consent.headers.get('location'));
  assert.equal(consent.status,200);const html=await consent.text();
  check('Consent displays the actual selected redirect hostname and full URI',html.includes('Redirect host: <strong>second.example</strong>')&&html.includes('Redirect URI: https://second.example/finish?tenant=one&amp;other=two')&&!html.includes('first.example'));
  check('Consent escapes client-controlled display fields',html.includes('&lt;img src=x onerror=&quot;attack()&quot;> Example')&&!html.includes('<img src=x')&&!html.includes('<script>'));
  const warning=html.indexOf('Client-provided name and links have not been verified. Check the redirect destination before approving.'),clientLink=html.indexOf('href="https://brand.example/about"');
  check('Consent warns about self-asserted names and links before showing client links',warning>=0&&clientLink>warning&&html.includes('href="https://privacy.example/policy"')&&html.includes('href="https://terms.example/terms"'));
  check('Client links report a different host or scheme from every registered redirect',html.includes('data-redirect-host-match="false"')&&html.includes('Different host or scheme from the registered redirects.'));
  const limited=await startServer({port:0,actorRuntime,authorizationProfile:profile,registrationRequestsPerMinute:1});
  try{const payload={method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://limit.example/callback'],token_endpoint_auth_method:'none'})};assert.equal((await fetch(limited.origin+'/register',payload)).status,201);const before=limited.adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace='clients'").get().n;const denied=await fetch(limited.origin+'/register',payload);assert.equal(denied.status,429);assert.ok(denied.headers.get('retry-after'));assert.equal(limited.adapters.db.prepare("SELECT count(*) AS n FROM records WHERE namespace='clients'").get().n,before);}finally{await limited.close()}
  check('Open registration admission rejects excess requests before creating another client',true);
  const localResponse=await browse(metadata.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['http://127.0.0.1:45123/callback'],application_type:'native',token_endpoint_auth_method:'none'})});assert.equal(localResponse.status,201);const localClient=await localResponse.json();
  const localConsent=await browse(metadata.authorization_endpoint+'?'+new URLSearchParams({...request,client_id:localClient.client_id,redirect_uri:localClient.redirect_uris[0]}));assert.equal(localConsent.status,200);
  check('Localhost-only redirects receive an additional application identity warning',(await localConsent.text()).includes('This application has no identifiable public HTTPS redirect origin.'));

  const fetched=[];const originalPerform=app.adapters.perform.bind(app.adapters);app.adapters.perform=async(type,event,data,session)=>{if(type==='urn:corpo:http'&&event==='http.document')fetched.push(data.url);return originalPerform(type,event,data,session)};
  const id='https://metadata-client.example/client.json',redirect='https://metadata-client.example/callback';
  const document={client_id:id,client_name:'CIMD client',redirect_uris:[redirect],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code']};
  const authorize=async(url,body=document,patch={})=>{app.adapters.documents.set(url,{status:200,body});return browse(metadata.authorization_endpoint+'?'+new URLSearchParams({client_id:url,redirect_uri:redirect,response_type:'code',scope:'mcp:read',code_challenge:hash(random()),code_challenge_method:'S256',prompt:'none',state:'cimd-state',...patch}))};
  const valid=await authorize(id);assert.equal(valid.status,302);assert.equal(new URL(valid.headers.get('location')).origin,new URL(redirect).origin);
  check('Advertised CIMD support fetches an unknown HTTPS URL-formatted client identifier',metadata.client_id_metadata_document_supported===true&&fetched.includes(id));
  for(const [key,client_id] of [['cimd-own-family',id],['cimd-other-family','https://other.example/client.json']])app.adapters.db.prepare('INSERT INTO records(namespace,key,version,value) VALUES(?,?,1,?)').run('families',key,JSON.stringify({client_id,revoked:false}));
  for(const wrong of [id+'?changed',id.toUpperCase()]){const bad=await authorize(id,{...document,client_id:wrong});assert.equal(bad.status,400);assert.ok(!bad.headers.has('location'));}
  check('Fetched CIMD client identifiers must match the requested URL exactly',true);
  check('CIMD identity mismatch revokes only that client persisted families',JSON.parse(app.adapters.db.prepare("SELECT value FROM records WHERE namespace='families' AND key='cimd-own-family'").get().value).revoked===true&&JSON.parse(app.adapters.db.prepare("SELECT value FROM records WHERE namespace='families' AND key='cimd-other-family'").get().value).revoked===false);
  for(const body of [[],null,{}, {...document,client_id:undefined},{...document,client_name:undefined},{...document,redirect_uris:undefined},{...document,redirect_uris:[]}]){const bad=await authorize(id,body);assert.equal(bad.status,400);assert.ok(!bad.headers.has('location'));}
  check('CIMD processing rejects nonobjects and missing required metadata',true);
  const cimdConsent=await authorize(id,document,{prompt:'consent'});assert.equal(cimdConsent.status,200);check('CIMD consent shows the Client Identifier URL hostname independently of client branding',(await cimdConsent.text()).includes('Application origin: <strong>metadata-client.example</strong>'));
  for(const badRedirect of ['https://attacker.example/callback',redirect.toUpperCase(),redirect+'?unregistered=true']){const bad=await authorize(id,document,{redirect_uri:badRedirect});assert.equal(bad.status,400);assert.ok(!bad.headers.has('location'));}
  check('CIMD authorization applies exact registered redirect matching before any redirect',true);
  const now=Math.floor(Date.now()/1000),claims={iss:app.origin,aud:app.origin+'/mcp',sub:'mcp-subject',client_id:client.client_id,jti:'mcp-policy-token',sid:'mcp-policy-family',iat:now,exp:now+300,scope:'mcp:read'};
  app.adapters.db.prepare('INSERT INTO records(namespace,key,version,value) VALUES(?,?,1,?)').run('families',claims.sid,JSON.stringify({revoked:false}));
  const rpc=JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami',arguments:{}}}),resource=token=>fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+token},body:rpc});
  const accepted=await resource(app.adapters.jwt('corpo',claims,'at+jwt'));assert.equal(accepted.status,200);assert.equal((await accepted.json()).result.content[0].text,claims.sub);
  const other=await resource(app.adapters.jwt('corpo',{...claims,aud:'https://other.example/mcp'},'at+jwt'));assert.equal(other.status,401);assert.ok(other.headers.get('www-authenticate').includes('resource_metadata="'+app.origin+'/.well-known/oauth-protected-resource/mcp"'));
  check('MCP resource rejects a signed access token issued for another resource',true);
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing MCP policy assertion '+name);for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared MCP policy assertion '+name);
  results.push({engine:actorRuntime==='tinyactors'?'tinyactors-embedded':'xstate',profile,checks});console.log(actorRuntime+' / '+profile+': '+checks.length+' MCP policy HTTP assertions passed');
 }finally{await app.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/mcp-policy.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
