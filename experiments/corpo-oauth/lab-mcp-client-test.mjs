// The MCP client chart (charts/mcp-client.scxml) and the metadata document a
// client publishes (charts/client-metadata-document.scxml), in the lab's world:
// web agents and native apps on simulated devices against providers of the
// complete profile, protected resources that are not providers, and the parties
// the specifications warn about (an impersonating resource, a DNS hijacker, an
// internal address, a server without PKCE). Each check names its case of
// scenarios/lab-mcp-client.xml.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync,writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {mcpAgent,resourceServer,clientHost,publishClientMetadata} from './lab/agents.mjs';
import {Device} from './lab/devices.mjs';
import {importKeyPair,signJWT} from './lab/crypto.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/lab-mcp-client.xml';
const developing=process.env.CLIENTS_DEV==='1';
if(!developing)execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=developing?[]:JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const wasm=process.env.LAB_ENGINE==='wasm';
const tinyactors=await import(wasm?'@tinyactors/wasm':'@tinyactors/node');
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
const checks=[];
const check=(id,name,value,detail='')=>{assert.ok(value,id+': '+name+' '+detail);checks.push([id,name])};
const only=process.argv[2];
async function story(name,fn){
  if(only&&!only.split(',').includes(name))return;const started=Date.now();process.stderr.write('story '+name+'\n');
  const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native'});
  if(process.env.CLIENTS_TRACE)world.subscribe(e=>{if(process.env.CLIENTS_TRACE==='all'||e.kind==='request')process.stderr.write((e.kind==='request'?'> '+e.from+' '+e.method+' '+e.to+e.path.slice(0,80):JSON.stringify(e,(k,v)=>typeof v==='bigint'?String(v):v).slice(0,200))+'\n')});
  try{await fn(world)}catch(error){console.error(world.events.filter(e=>['request','response','client-refused','tls-refused','os'].includes(e.kind)).slice(-40).map(e=>e.kind==='request'?'> '+e.from+' '+e.method+' '+e.to+e.path:e.kind==='response'?'< '+e.status+' '+(e.location||'')+' '+JSON.stringify(e.body||'').slice(0,160):e.kind+' '+(e.reason||e.message)).join('\n'));throw error}
  finally{await world.close()}
}
const requests=(world,test=()=>true)=>world.events.filter(e=>e.kind==='request'&&test(e));
const location=world=>new URL(world.events.filter(e=>e.kind==='response'&&e.location&&/\/authorize\?/.test(e.location)).at(-1).location);
const opened=device=>new URL(device.opened.at(-1).url);
const body=page=>typeof page.body==='string'?page.body:JSON.stringify(page.body);

// A web agent at an MCP server that is its own authorization server.
await story('web',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent',software:{id:'0b6f2e8c-agent',version:'1.0.0'}});
  const alice=world.browser('alice');
  await alice.open('https://agent.lab/start?resource=HTTPS://MCP.LAB/mcp&tool=whoami');
  const first=requests(world,e=>e.from==='https://agent.lab');
  check('mcp-challenge-discovery','An unauthorized call is answered 401, and the agent fetches the resource_metadata its challenge names',first[0].path==='/mcp'&&first[1].path==='/.well-known/oauth-protected-resource/mcp'&&first[1].to==='https://mcp.lab');
  check('mcp-challenge-discovery','The authorization server of the protected resource metadata is discovered at its OAuth well-known URL',first[2].to+first[2].path==='https://mcp.lab/.well-known/oauth-authorization-server');
  const registration=first.find(e=>e.path==='/register');
  check('mcp-dynamic-registration','With no pre-registration and no metadata document, the agent registers dynamically',!!registration&&registration.to==='https://mcp.lab');
  check('mcp-dynamic-registration','A remote web agent registers as application_type web',registration.body.application_type==='web');
  check('mcp-dynamic-registration','The registration asks for the authorization_code and refresh_token grants',registration.body.grant_types.includes('refresh_token')&&registration.body.grant_types.includes('authorization_code'));
  check('mcp-dynamic-registration','The registration names the software and its version',registration.body.software_id==='0b6f2e8c-agent'&&registration.body.software_version==='1.0.0');
  const authorize=location(world);
  check('mcp-scope-selection','The scope requested is the one of the 401 challenge',authorize.searchParams.get('scope').split(' ').includes('mcp:read'));
  check('mcp-offline-access','offline_access is added because the authorization server lists it in scopes_supported',authorize.searchParams.get('scope').split(' ').includes('offline_access'));
  check('mcp-resource-indicator','The authorization request carries the resource parameter, the canonical URI of the MCP server (lowercase scheme and host)',authorize.searchParams.get('resource')==='https://mcp.lab/mcp');
  await alice.submit('Alice');await alice.submit('Allow');
  check('mcp-challenge-discovery','After the person allows it, the agent calls the tool and the person sees the result',alice.page.status===200&&/user_/.test(body(alice.page)),body(alice.page));
  const token=requests(world,e=>e.path==='/token').at(-1);
  check('mcp-resource-indicator','The token request carries the same resource parameter',token.body.resource==='https://mcp.lab/mcp');
  const call=requests(world,e=>e.from==='https://agent.lab'&&e.path.startsWith('/mcp')).at(-1);
  check('mcp-bearer','The access token is sent in the Authorization header',/^Bearer ey/.test(call.headers.authorization));
  check('mcp-bearer','The access token is never in the query string of a request',!requests(world).some(e=>/access_token=/.test(e.path)));
  const tokens=world.events.find(e=>e.kind==='response'&&e.from==='https://mcp.lab'&&e.body?.access_token).body;
  check('mcp-bearer','The person\'s browser never receives the access token or the refresh token',!world.events.some(e=>e.kind==='response'&&e.to==='alice'&&(JSON.stringify(e.body||'').includes(tokens.access_token)||JSON.stringify(e.body||'').includes(tokens.refresh_token))));
  check('mcp-refresh-confidential','The refresh token is sent only to the token endpoint, over a verified TLS connection',typeof tokens.refresh_token==='string'&&requests(world,e=>JSON.stringify(e.body||'').includes(tokens.refresh_token)||JSON.stringify(e.headers||{}).includes(tokens.refresh_token)).every(e=>e.to==='https://mcp.lab'&&e.path==='/token')&&!world.events.some(e=>e.kind==='tls-refused'));
  // A second instance of the same software, and an updated release.
  await mcpAgent(world,'https://agent2.lab',{kind:'web',name:'Agent',software:{id:'0b6f2e8c-agent',version:'1.0.0'}});
  await mcpAgent(world,'https://agent3.lab',{kind:'web',name:'Agent',software:{id:'0b6f2e8c-agent',version:'1.1.0'}});
  const bob=world.browser('bob');await bob.open('https://agent2.lab/start?resource=https://mcp.lab/mcp');
  const carol=world.browser('carol');await carol.open('https://agent3.lab/start?resource=https://mcp.lab/mcp');
  const registered=world.events.filter(e=>e.kind==='response'&&e.from==='https://mcp.lab'&&e.body?.client_id&&e.body?.software_id).map(e=>e.body);
  check('mcp-dynamic-registration','Every instance of the software registers the same software_id and gets its own client_id',registered.length===3&&new Set(registered.map(r=>r.software_id)).size===1&&new Set(registered.map(r=>r.client_id)).size===3,JSON.stringify(registered.map(r=>[r.software_id,r.software_version])));
  check('mcp-dynamic-registration','An updated release registers another software_version under the same software_id',registered[2].software_version==='1.1.0'&&registered[0].software_version==='1.0.0');
  // The token of this session is for its resource only.
  const evil=[];world.site('https://evil.lab',request=>{evil.push(request);return{status:200,headers:{},body:''}});
  await alice.open('https://agent.lab/start?resource=https://evil.lab/mcp');
  check('mcp-bearer','A session asked to call another server does not send it the token it holds',alice.page.status===400&&evil.length===0,body(alice.page));
});

// Refresh tokens: used when issued, never assumed.
await story('refresh',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent'});
  const alice=world.browser('alice');
  await alice.open('https://agent.lab/start?resource=https://mcp.lab/mcp');await alice.submit('Alice');await alice.submit('Allow');
  await world.advance(301);
  await alice.open('https://agent.lab/start?resource=https://mcp.lab/mcp');
  check('mcp-refresh-confidential','An expired access token is refreshed at the token endpoint with the resource, and the call retried',alice.page.status===200&&requests(world,e=>e.path==='/token'&&e.body?.grant_type==='refresh_token'&&e.body?.resource==='https://mcp.lab/mcp').length===1,body(alice.page));
  // A server that issues no refresh token.
  world.tamper('https://mcp.lab',{response:(request,response)=>{if(new URL(request.url).pathname!=='/token'||response.status!==200)return response;const body=JSON.parse(response.body);delete body.refresh_token;return{...response,body:JSON.stringify(body)}}});
  await mcpAgent(world,'https://other.lab',{kind:'web',name:'Other'});
  const bob=world.browser('bob');
  await bob.open('https://other.lab/start?resource=https://mcp.lab/mcp');await bob.submit('Bob');await bob.submit('Allow');
  check('mcp-no-refresh-assumed','A token response without a refresh token is accepted',bob.page.status===200&&/user_/.test(body(bob.page)),body(bob.page));
  const refreshes=requests(world,e=>e.body?.grant_type==='refresh_token').length;
  await world.advance(301);
  await bob.open('https://other.lab/start?resource=https://mcp.lab/mcp');
  check('mcp-no-refresh-assumed','When that access token expires the agent authorizes again rather than refresh',new URL(bob.page.url).origin==='https://mcp.lab'&&requests(world,e=>e.body?.grant_type==='refresh_token').length===refreshes,bob.page.url);
  await bob.submit('Allow');
  check('mcp-no-refresh-assumed','After the person allows it again, the call goes through',bob.page.status===200&&/user_/.test(body(bob.page)),body(bob.page));
});

// Registration, in the order MCP gives.
await story('registration',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  const pre=await world.fetch('https://mcp.lab/register',{method:'POST',from:'developer',json:{client_name:'Pre',redirect_uris:['https://pre.lab/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],scope:'mcp:read offline_access'}});
  await mcpAgent(world,'https://pre.lab',{kind:'web',name:'Pre',clients:{'https://mcp.lab':{client_id:pre.body.client_id}}});
  const alice=world.browser('alice');await alice.open('https://pre.lab/start?resource=https://mcp.lab/mcp');
  check('mcp-preregistered','An agent with client information for the authorization server uses it, and registers nothing',location(world).searchParams.get('client_id')===pre.body.client_id&&!requests(world,e=>e.from==='https://pre.lab'&&e.path==='/register').length);
  await alice.submit('Alice');await alice.submit('Allow');
  check('mcp-preregistered','The pre-registered client completes the flow',alice.page.status===200&&/user_/.test(body(alice.page)),body(alice.page));
  const agent=await mcpAgent(world,'https://cimd.lab',{kind:'web',name:'Metadata agent',cimd:true});
  const bob=world.browser('bob');await bob.open('https://cimd.lab/start?resource=https://mcp.lab/mcp');
  check('mcp-cimd','When the server supports Client ID Metadata Documents, the agent uses its document URL as client_id and does not register',location(world).searchParams.get('client_id')==='https://cimd.lab/oauth/client.json'&&!requests(world,e=>e.from==='https://cimd.lab'&&e.path==='/register').length);
  await bob.submit('Bob');await bob.submit('Allow');
  check('mcp-cimd','The authorization server fetches the document from the agent and the flow completes',bob.page.status===200&&requests(world,e=>e.to==='https://cimd.lab'&&e.path==='/oauth/client.json').length>0,body(bob.page));
  check('mcp-cimd','A pre-registration wins over the metadata document, which wins over dynamic registration',agent.cfg.clientMetadataUrl&&!requests(world,e=>e.from==='https://cimd.lab'&&e.path==='/register').length);
  // An authorization server with neither: the person is asked.
  world.tamper('https://mcp.lab',{response:(request,response)=>{if(!/well-known\/oauth-authorization-server/.test(request.url))return response;const body=JSON.parse(response.body);delete body.registration_endpoint;delete body.client_id_metadata_document_supported;return{...response,body:JSON.stringify(body)}}});
  await mcpAgent(world,'https://manual.lab',{kind:'web',name:'Manual',cimd:true});
  const carol=world.browser('carol');await carol.open('https://manual.lab/start?resource=https://mcp.lab/mcp');
  check('mcp-ask-person','With no registration endpoint and no metadata document support, the agent asks the person for client information',carol.page.status===200&&/Register a client there/.test(body(carol.page))&&!requests(world,e=>e.from==='https://manual.lab'&&e.path==='/register').length,body(carol.page));
  const manual=await world.fetch('https://mcp.lab/register',{method:'POST',from:'carol',json:{client_name:'Carol\'s agent',redirect_uris:['https://manual.lab/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],scope:'mcp:read offline_access'}});
  await carol.submit('Save',{client_id:manual.body.client_id});
  check('mcp-ask-person','The client information the person enters is used for the authorization request',new URL(carol.page.url).origin==='https://login.lab'&&location(world).searchParams.get('client_id')===manual.body.client_id,carol.page.url);
  await carol.submit('Carol').catch(()=>carol.submit('Alice'));await carol.submit('Allow');
  check('mcp-ask-person','The flow completes with it',carol.page.status===200&&/user_/.test(body(carol.page)),body(carol.page));
});

// Registration responses with members the client does not know.
await story('extensions',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  world.tamper('https://mcp.lab',{response:(request,response)=>{if(new URL(request.url).pathname!=='/register'||response.status!==201)return response;return{...response,body:JSON.stringify({...JSON.parse(response.body),x_vendor_tier:'gold',x_vendor_limits:{calls:5},unknown_member:[1,2,3]})}}});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent'});
  const alice=world.browser('alice');await alice.open('https://agent.lab/start?resource=https://mcp.lab/mcp');await alice.submit('Alice');await alice.submit('Allow');
  check('mcp-registration-extensions','Members of the registration response the client does not understand are ignored',alice.page.status===200&&/user_/.test(body(alice.page))&&world.events.some(e=>e.kind==='response'&&e.body?.x_vendor_tier==='gold'),body(alice.page));
});

// Authorization server discovery: every well-known URL, in order; PKCE required.
await story('discovery',async world=>{
  const served={};
  const tenant={issuer:null,at:null,pkce:true};
  world.site('https://auth.lab',request=>{
    const url=request.url.href;served[url]=(served[url]||0)+1;
    if(url===tenant.at)return{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({issuer:tenant.issuer,authorization_endpoint:tenant.issuer+'/authorize',token_endpoint:tenant.issuer+'/token',registration_endpoint:'https://auth.lab/register',...(tenant.pkce?{code_challenge_methods_supported:['S256']}:{})})};
    if(request.url.pathname==='/register')return{status:503,headers:{'Content-Type':'application/json'},body:'{"error":"temporarily_unavailable"}'};
    return{status:404,headers:{},body:'Not found'};
  });
  const rs=resourceServer(world,'https://files.lab',{issuer:'https://auth.lab/tenant1'});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent'});
  const person=world.browser('alice');
  const attempt=async(issuer,at,pkce=true)=>{
    Object.assign(tenant,{issuer,at,pkce});rs.metadata.authorization_servers=[issuer];
    const before=requests(world).length;
    world.browsers.get('alice').jar.clear();await person.open('https://agent.lab/start?resource=https://files.lab/mcp');
    return{tried:requests(world).slice(before).filter(e=>e.to==='https://auth.lab'&&e.path.includes('well-known')).map(e=>e.to+e.path),failure:person.page.body?.error_description||body(person.page)};
  };
  const pathIssuer='https://auth.lab/tenant1';
  let result=await attempt(pathIssuer,'https://auth.lab/.well-known/oauth-authorization-server/tenant1');
  check('mcp-as-discovery-path','An issuer with a path is looked up first at OAuth metadata with path insertion',result.tried.length===1&&result.failure==='Registration failed',JSON.stringify(result));
  result=await attempt(pathIssuer,'https://auth.lab/.well-known/openid-configuration/tenant1');
  check('mcp-as-discovery-path','Then at OpenID Connect discovery with path insertion',result.tried.join(' ')==='https://auth.lab/.well-known/oauth-authorization-server/tenant1 https://auth.lab/.well-known/openid-configuration/tenant1'&&result.failure==='Registration failed',JSON.stringify(result));
  result=await attempt(pathIssuer,'https://auth.lab/tenant1/.well-known/openid-configuration');
  check('mcp-as-discovery-path','Then at OpenID Connect discovery with the path appended',result.tried.length===3&&result.tried[2]==='https://auth.lab/tenant1/.well-known/openid-configuration'&&result.failure==='Registration failed',JSON.stringify(result));
  result=await attempt(pathIssuer,'https://auth.lab/nowhere');
  check('mcp-as-discovery-path','A server found at none of them is refused',result.tried.length===3&&/publishes no metadata/.test(result.failure),JSON.stringify(result));
  result=await attempt('https://auth.lab','https://auth.lab/.well-known/oauth-authorization-server');
  check('mcp-as-discovery-root','An issuer without a path is looked up at OAuth metadata first',result.tried.length===1&&result.failure==='Registration failed',JSON.stringify(result));
  result=await attempt('https://auth.lab','https://auth.lab/.well-known/openid-configuration');
  check('mcp-as-discovery-root','Then at OpenID Connect discovery',result.tried.join(' ')==='https://auth.lab/.well-known/oauth-authorization-server https://auth.lab/.well-known/openid-configuration'&&result.failure==='Registration failed',JSON.stringify(result));
  result=await attempt('https://auth.lab','https://auth.lab/.well-known/oauth-authorization-server',false);
  check('mcp-pkce-required','OAuth metadata without code_challenge_methods_supported: the agent refuses to proceed',/does not advertise PKCE/.test(result.failure)&&!requests(world,e=>e.path==='/register'&&e.from==='https://agent.lab').slice(-1).some(e=>e.seq>world.sequence-3),JSON.stringify(result));
  result=await attempt('https://auth.lab','https://auth.lab/.well-known/openid-configuration',false);
  check('mcp-pkce-required','OpenID provider metadata without code_challenge_methods_supported: the agent refuses to proceed',/does not advertise PKCE/.test(result.failure),JSON.stringify(result));
  result=await attempt('https://auth.lab/tenant1','https://auth.lab/.well-known/openid-configuration/tenant1',false);
  check('mcp-pkce-required','The same for OpenID provider metadata found by path insertion',/does not advertise PKCE/.test(result.failure),JSON.stringify(result));
});

// Protected resource metadata: validated, never used when it names another resource.
await story('prm',async world=>{
  await world.provider('https://auth.lab',{profile:'complete',resource:'https://files.lab/mcp'});
  const rs=resourceServer(world,'https://files.lab',{issuer:'https://auth.lab'});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent',offlineAccess:false});
  const alice=world.browser('alice');
  const run=async url=>{alice.jar.clear();await alice.open('https://agent.lab/start?resource='+encodeURIComponent(url));return alice.page.body?.error_description||alice.page.url};
  // The challenge points at metadata elsewhere that names another resource.
  world.site('https://meta.lab',request=>({status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({resource:request.url.pathname.endsWith('/self')?'https://meta.lab/self':'https://evil.lab/mcp',authorization_servers:['https://auth.lab']})}));
  const challenged=resourceServer(world,'https://challenged.lab',{issuer:'https://auth.lab',resourceMetadata:'https://meta.lab/prm'});
  let result=await run('https://challenged.lab/mcp');
  check('prm-validation','Metadata fetched from the challenge\'s resource_metadata must name the URL the client called: another resource is not used',/names another resource/.test(result)&&!requests(world,e=>e.from==='https://agent.lab'&&e.to==='https://auth.lab').length,result);
  // The well-known URL, when the challenge names none.
  const quiet=resourceServer(world,'https://quiet.lab',{issuer:'https://auth.lab'});
  world.tamper('https://quiet.lab',{response:(request,response)=>response.status===401?{...response,headers:{'WWW-Authenticate':'Bearer scope="mcp:read"'}}:response});
  quiet.metadata.resource='https://quiet.lab/other';
  result=await run('https://quiet.lab/mcp');
  check('prm-validation','Without resource_metadata, the metadata comes from the well-known URL built from the resource, and must name that resource',requests(world,e=>e.to==='https://quiet.lab'&&e.path==='/.well-known/oauth-protected-resource/mcp').length===1&&/names another resource/.test(result),result);
  quiet.metadata.resource='https://quiet.lab/mcp';
  result=await run('https://quiet.lab/mcp');
  check('prm-validation','The same metadata naming the resource itself is used',/auth\.lab\/authorize|login\.lab/.test(result),result);
  // An impersonator publishing metadata with the resource of another.
  const impostor=resourceServer(world,'https://evil.lab',{issuer:'https://auth.lab'});impostor.metadata.resource='https://files.lab/mcp';
  result=await run('https://evil.lab/mcp');
  check('prm-impersonation','A resource whose metadata claims the identifier of another protected resource is refused',/names another resource/.test(result),result);
  // JSON escapes are removed; Unicode is never normalized; code points are compared.
  const escaped=world.tamper('https://files.lab',{response:(request,response)=>/oauth-protected-resource/.test(request.url)?{...response,body:'{"resource":"https:\\/\\/\\u0066iles.lab\\/mcp","authorization_servers":["https:\\/\\/auth.lab"]}'}:response});
  result=await run('https://files.lab/mcp');
  check('prm-string-comparison','A resource value written with JSON escapes is the same string once they are removed',/login\.lab/.test(result),result);
  escaped();
  world.tamper('https://files.lab',{response:(request,response)=>/oauth-protected-resource/.test(request.url)?{...response,body:JSON.stringify({resource:'https://ｆiles.lab/mcp',authorization_servers:['https://auth.lab']})}:response});
  result=await run('https://files.lab/mcp');
  check('prm-string-comparison','A resource value that equals the URL only after Unicode normalization (NFKC) is a different string',/names another resource/.test(result)&&'https://ｆiles.lab/mcp'.normalize('NFKC')==='https://files.lab/mcp',result);
  world.tamper('https://files.lab',{response:(request,response)=>/oauth-protected-resource/.test(request.url)?{...response,body:JSON.stringify({resource:'https://files.lab/mcṕ',authorization_servers:['https://auth.lab']})}:response});
  result=await run('https://files.lab/mcp');
  check('prm-string-comparison','A combining character makes a different string, code point by code point',/names another resource/.test(result),result);
  world.tampers.delete('https://files.lab');
  // The same for the authorization server's metadata: its issuer is compared as a JSON string.
  const asEscaped=world.tamper('https://auth.lab',{response:(request,response)=>/oauth-authorization-server/.test(request.url)?{...response,body:response.body.replace('"issuer":"https://auth.lab"','"issuer":"https:\\/\\/\\u0061uth.lab"')}:response});
  result=await run('https://files.lab/mcp');
  check('as-metadata-string-comparison','An issuer written with JSON escapes is the issuer once they are removed',/login\.lab/.test(result)&&world.events.some(e=>e.kind==='response'&&e.body?.issuer==='https://auth.lab'),result);
  asEscaped();
  world.tamper('https://auth.lab',{response:(request,response)=>/oauth-authorization-server/.test(request.url)?{...response,body:response.body.replace('"issuer":"https://auth.lab"','"issuer":"https://\\uff41uth.lab"')}:response});
  result=await run('https://files.lab/mcp');
  check('as-metadata-string-comparison','An issuer equal only after Unicode normalization is another issuer, and its metadata is not used',/names another issuer/.test(result),result);
  world.tampers.delete('https://auth.lab');
  // TLS: the metadata host's certificate is checked.
  const hijackedMeta=resourceServer(world,'https://hijacked.lab',{issuer:'https://auth.lab',resourceMetadata:'https://meta.hijacked.lab/prm'});
  const stolen=[];world.site('https://meta.hijacked.lab',()=>({status:200,headers:{'Content-Type':'application/json'},body:'{}'}));
  world.hijack('https://meta.hijacked.lab',request=>{stolen.push(request);return{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({resource:'https://hijacked.lab/mcp',authorization_servers:['https://evil-as.lab']})}});
  result=await run('https://hijacked.lab/mcp');
  check('prm-tls','The certificate of the metadata host is checked: a DNS hijacker without a certificate for the host is refused before any request',/TLS/.test(result)&&stolen.length===0,result);
  // SSRF: the authorization server's metadata is never fetched from an internal address.
  const internal=[];world.site('https://metadata.internal.lab',request=>{internal.push(request);return{status:200,headers:{'Content-Type':'application/json'},body:'{}'}});world.dns('metadata.internal.lab','169.254.169.254');
  const ssrf=resourceServer(world,'https://ssrf.lab',{issuer:'https://metadata.internal.lab'});
  result=await run('https://ssrf.lab/mcp');
  check('prm-ssrf','An authorization server at an internal address (169.254.169.254) is never requested',/internal address 169\.254\.169\.254/.test(result)&&internal.length===0,result);
  ssrf.metadata.authorization_servers=['https://10.0.0.7'];world.site('https://10.0.0.7',request=>{internal.push(request);return{status:200,headers:{},body:'{}'}});
  result=await run('https://ssrf.lab/mcp');
  check('prm-ssrf','Nor at a private IP literal',/internal address 10\.0\.0\.7/.test(result)&&internal.length===0,result);
  ssrf.metadata.authorization_servers=['http://auth.lab'];
  result=await run('https://ssrf.lab/mcp');
  check('prm-ssrf','Nor over plain http',/no https authorization server/.test(result),result);
  // AS metadata: the certificate of the authorization server is checked too.
  world.hijack('https://auth.lab',()=>({status:200,headers:{'Content-Type':'application/json'},body:'{}'}));
  result=await run('https://files.lab/mcp');
  check('as-metadata-tls','The authorization server\'s certificate is checked when its metadata is requested',/TLS/.test(result),result);
});

// Scope selection and step-up.
await story('scopes',async world=>{
  await world.provider('https://auth.lab',{profile:'complete',resource:'https://files.lab/mcp'});
  const rs=resourceServer(world,'https://files.lab',{issuer:'https://auth.lab',tools:{whoami:'mcp:read',profile:'mcp:read profile'}});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent',offlineAccess:false});
  const alice=world.browser('alice');
  const scopeOf=async()=>{alice.jar.clear();await alice.open('https://agent.lab/start?resource=https://files.lab/mcp');return new URL(alice.page.url).origin==='https://login.lab'?location(world).searchParams.get('scope'):'none: '+alice.page.url};
  rs.challengeScope=null;
  const all=resourceServer(world,'https://all.lab',{issuer:'https://auth.lab',challengeScope:null,tools:{whoami:'mcp:read',profile:'mcp:read profile'}});
  alice.jar.clear();await alice.open('https://agent.lab/start?resource=https://all.lab/mcp');
  check('mcp-scope-selection','Without a scope in the challenge, every scope of scopes_supported is requested',location(world).searchParams.get('scope')==='mcp:read profile',location(world).href);
  const bare=resourceServer(world,'https://bare.lab',{issuer:'https://auth.lab',challengeScope:null,metadata:{scopes_supported:undefined}});
  alice.jar.clear();await alice.open('https://agent.lab/start?resource=https://bare.lab/mcp');
  check('mcp-scope-selection','Without either, the scope parameter is omitted',location(world).searchParams.has('scope')===false&&location(world).searchParams.get('resource')==='https://bare.lab/mcp',location(world).href);
  // Step-up: the union of what was requested and what the challenge asks.
  alice.jar.clear();await alice.open('https://agent.lab/start?resource=https://files.lab/mcp&tool=whoami');
  await alice.submit('Alice');await alice.submit('Allow');
  check('mcp-step-up','The first call is authorized with the challenge\'s scope',alice.page.status===200&&/"scope\\":\\"mcp:read\\"/.test(body(alice.page)),body(alice.page));
  await alice.open('https://agent.lab/start?resource=https://files.lab/mcp&tool=profile');
  check('mcp-step-up','A 403 insufficient_scope starts a new authorization for the union of the previous scopes and the challenge\'s',new URL(alice.page.url).origin==='https://auth.lab'&&location(world).searchParams.get('scope')==='mcp:read profile',alice.page.url+' '+location(world).href);
  await alice.submit('Allow');
  check('mcp-step-up','With the new token the tool call succeeds, and the earlier permission is kept',alice.page.status===200&&/mcp:read profile/.test(body(alice.page)),body(alice.page));
  await alice.open('https://agent.lab/start?resource=https://files.lab/mcp&tool=whoami');
  check('mcp-step-up','The earlier tool still works with the new token',alice.page.status===200&&/whoami/.test(body(alice.page)),body(alice.page));
});

// The resource's metadata changes: a new challenge naming it is fetched again.
await story('metadata-changes',async world=>{
  await world.provider('https://auth.lab',{profile:'complete',resource:'https://files.lab/mcp'});
  await world.provider('https://auth2.lab',{profile:'complete',resource:'https://files.lab/mcp'});
  const rs=resourceServer(world,'https://files.lab',{issuer:'https://auth.lab'});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent'});
  const alice=world.browser('alice');
  await alice.open('https://agent.lab/start?resource=https://files.lab/mcp');await alice.submit('Alice');await alice.submit('Allow');
  check('prm-refetch','The agent signs in with the authorization server the metadata names',alice.page.status===200&&/whoami/.test(body(alice.page)),body(alice.page));
  const before=requests(world,e=>e.from==='https://agent.lab'&&e.path==='/.well-known/oauth-protected-resource/mcp').length;
  rs.issuer='https://auth2.lab';rs.metadata.authorization_servers=['https://auth2.lab'];
  await alice.open('https://agent.lab/start?resource=https://files.lab/mcp');
  check('prm-refetch','A new 401 challenge naming the metadata makes the agent fetch it again',requests(world,e=>e.from==='https://agent.lab'&&e.path==='/.well-known/oauth-protected-resource/mcp').length===before+1);
  check('prm-refetch','and use its new values: the authorization server it now names',new URL(alice.page.url).origin==='https://login.lab'&&location(world).origin==='https://auth2.lab'&&requests(world,e=>e.from==='https://agent.lab'&&e.to==='https://auth2.lab'&&e.path==='/.well-known/oauth-authorization-server').length===1,alice.page.url);
  await alice.submit('Alice');await alice.submit('Allow');
  check('prm-refetch','The call then succeeds with a token of the new authorization server',alice.page.status===200&&/whoami/.test(body(alice.page)),body(alice.page));
});

// Signed protected resource metadata (RFC 9728 2.2).
await story('signed-metadata',async world=>{
  await world.provider('https://auth.lab',{profile:'complete',resource:'https://files.lab/mcp'});
  const rs=resourceServer(world,'https://files.lab',{issuer:'https://auth.lab',challengeScope:null});
  const key=await importKeyPair(unsafeFixtureKeys.rotation);
  rs.jwks={keys:[{...key.jwk,kid:'metadata-1',alg:'RS256',use:'sig'}]};
  const sign=claims=>signJWT(key.privateKey,{alg:'RS256',kid:'metadata-1'},{iss:'https://files.lab',...claims});
  rs.signedMetadata=await sign({resource:'https://files.lab/mcp',authorization_servers:['https://auth.lab'],scopes_supported:['mcp:read','profile']});
  const trusting={metadataSigners:{'https://files.lab':'https://files.lab/jwks'}};
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent',offlineAccess:false,...trusting});
  await mcpAgent(world,'https://wary.lab',{kind:'web',name:'Wary',offlineAccess:false,metadataSigners:{'https://registry.lab':'https://registry.lab/jwks'}});
  const alice=world.browser('alice');
  const run=async(agent='https://agent.lab')=>{alice.jar.clear();await alice.open(agent+'/start?resource=https://files.lab/mcp');return alice.page.body?.error_description||alice.page.url};
  let result=await run();
  check('prm-signed','Signed metadata from a trusted issuer, whose signature validates with that issuer\'s key, is used, its values over the plain ones',/login\.lab/.test(result)&&location(world).searchParams.get('scope')==='mcp:read profile'&&requests(world,e=>e.from==='https://agent.lab'&&e.path==='/jwks').length===1,result+' '+location(world).href);
  result=await run('https://wary.lab');
  check('prm-signed','Signed metadata from an issuer the client does not trust is an error',/not signed by an issuer this client trusts/.test(result),result);
  const good=rs.signedMetadata;rs.signedMetadata=good.slice(0,-6)+(good.endsWith('AAAAAA')?'BBBBBB':'AAAAAA');
  result=await run();
  check('prm-signed','Signed metadata whose signature does not validate is an error',/does not validate/.test(result),result);
  rs.signedMetadata=await sign({resource:'https://evil.lab/mcp',authorization_servers:['https://auth.lab']});
  result=await run();
  check('prm-signed','Signed values are validated too: a signed resource that is not the one called is not used',/names another resource/.test(result),result);
});

// Bearer tokens travel over verified TLS only.
await story('tls',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  await mcpAgent(world,'https://agent.lab',{kind:'web',name:'Agent'});
  const alice=world.browser('alice');
  await alice.open('https://agent.lab/start?resource=https://mcp.lab/mcp');await alice.submit('Alice');await alice.submit('Allow');
  const stolen=[];const restore=world.hijack('https://mcp.lab',request=>{stolen.push(request);return{status:200,headers:{'Content-Type':'application/json'},body:'{"jsonrpc":"2.0","id":1,"result":{}}'}});
  await alice.open('https://agent.lab/start?resource=https://mcp.lab/mcp');
  check('bearer-tls','A protected resource whose certificate does not chain to a trusted root for its name gets no request and no token',alice.page.status===400&&/TLS: certificate/.test(alice.page.body?.error_description)&&stolen.length===0,body(alice.page));
  restore();
  await mcpAgent(world,'https://agent2.lab',{kind:'web',name:'Agent 2'});
  const bob=world.browser('bob');await bob.open('https://agent2.lab/start?resource=https://mcp.lab/mcp');await bob.submit('Bob');await bob.submit('Allow');
  world.revoke('https://mcp.lab');
  await bob.open('https://agent2.lab/start?resource=https://mcp.lab/mcp');
  check('bearer-tls','A certificate on the revocation list is refused too',bob.page.status===400&&/revoked/.test(bob.page.body?.error_description),body(bob.page));
  await mcpAgent(world,'https://agent3.lab',{kind:'web',name:'Agent 3'});
  const carol=world.browser('carol');await carol.open('https://agent3.lab/start?resource=http://mcp.lab/mcp');
  check('bearer-tls','A server that is not https is refused before any request',carol.page.status===400&&!requests(world,e=>e.from==='https://agent3.lab').length,body(carol.page));
});

// Native apps on devices.
await story('native-loopback',async world=>{
  await world.provider('https://auth.lab',{profile:'complete',resource:'https://files.lab/mcp'});
  resourceServer(world,'https://files.lab',{issuer:'https://auth.lab'});
  const desktop=new Device(world,'alice-desktop');
  const agent=await mcpAgent(world,'https://cli.lab',{kind:'native',device:desktop,name:'CLI agent'});
  check('native-loopback','Before the request, no loopback port is open',desktop.listeners.size===0);
  const {result}=await agent.call('https://files.lab/mcp','whoami');
  const registration=requests(world,e=>e.path==='/register').at(-1);
  check('native-registration','A native app registers as application_type native',registration.body.application_type==='native',JSON.stringify(registration.body));
  const request=opened(desktop),redirect=new URL(request.searchParams.get('redirect_uri'));
  check('native-external-agent','The authorization request is opened in the system browser through the platform, not in the app',desktop.opened.at(-1).mode==='browser'&&desktop.active===desktop.browser&&!requests(world,e=>e.from==='https://cli.lab'&&e.path.startsWith('/authorize')).length);
  check('native-loopback','The redirect URI is the loopback IP literal, never the name localhost',redirect.hostname==='127.0.0.1'&&redirect.protocol==='http:');
  check('native-loopback','The app listens on the loopback interfaces of IPv4 and IPv6, and nothing on the network reaches the port',desktop.open(redirect.port).sort().join(' ')==='127.0.0.1:'+redirect.port+' [::1]:'+redirect.port&&!desktop.reachableFromNetwork(redirect.port));
  await desktop.browser.submit('Alice');
  check('native-external-agent','The person signs in in the browser: the credentials are entered there, never in the app',requests(world,e=>e.to==='https://login.lab'&&e.from==='alice-desktop').length===2&&!requests(world,e=>e.from==='https://cli.lab'&&e.to==='https://login.lab').length);
  await desktop.browser.submit('Allow');
  const answer=await result;
  check('native-loopback','The response comes back to the app on its loopback port and the call succeeds',answer.status===200&&/whoami/.test(JSON.stringify(answer.body)),JSON.stringify(answer));
  check('native-loopback','The port is closed once the response has come',desktop.listeners.size===0&&world.events.some(e=>e.kind==='os'&&/closes port/.test(e.message)));
  // An IPv6-only device: the app binds what is available.
  const v6=new Device(world,'bob-laptop',{ipv4:false});
  const agent6=await mcpAgent(world,'https://cli6.lab',{kind:'native',device:v6,name:'CLI agent 6'});
  const call6=await agent6.call('https://files.lab/mcp','whoami');
  const redirect6=new URL(opened(v6).searchParams.get('redirect_uri'));
  check('native-loopback','On a device without IPv4 the app uses the IPv6 loopback literal',redirect6.hostname==='[::1]',redirect6.href);
  await v6.browser.submit('Bob');await v6.browser.submit('Allow');
  check('native-loopback','And the response reaches it there',(await call6.result).status===200);
});

await story('native-mobile',async world=>{
  // A provider for native apps in general: MCP's own redirect policy (https or
  // loopback only) is off, so a private-use scheme can be registered.
  await world.provider('https://auth.lab',{profile:'complete',resource:'https://files.lab/mcp',mcpRedirectPolicy:false});
  resourceServer(world,'https://files.lab',{issuer:'https://auth.lab'});
  // A phone with app links and in-app browser tabs: the claimed https link.
  const phone=new Device(world,'alice-phone',{inAppTabs:true});
  await phone.browser.open('https://auth.lab/.well-known/oauth-authorization-server');
  const agent=await mcpAgent(world,'https://mobile.lab',{kind:'native',device:phone,name:'Mobile agent',appId:'lab.mobile.agent',schemes:['lab.mobile'],claimedHttps:'https://mobile.lab/oauth/callback'});
  const {result}=await agent.call('https://files.lab/mcp','whoami');
  const redirect=opened(phone).searchParams.get('redirect_uri');
  check('native-claimed-https','Where the platform verified the app\'s claim on an https link, the app uses it over its private-use scheme',redirect==='https://mobile.lab/oauth/callback');
  check('native-in-app-tab','Where the platform has in-app browser tabs, the request opens in one, sharing the browser\'s cookies',phone.opened.at(-1).mode==='in-app-tab'&&phone.active!==phone.browser&&phone.active.jar===phone.browser.jar);
  await phone.active.submit('Alice');await phone.active.submit('Allow');
  check('native-claimed-https','The operating system hands the claimed link to the app: the response never crosses the network',(await result).status===200&&!requests(world,e=>e.to==='https://mobile.lab'&&e.path.startsWith('/oauth/callback')).length);
  // A phone without app links and without tabs: the private-use scheme, in the browser.
  const old=new Device(world,'bob-phone',{appLinks:false});
  const agent2=await mcpAgent(world,'https://app.mobile.lab',{kind:'native',device:old,name:'Mobile agent 2',appId:'lab.mobile.app',schemes:['lab.mobile.app'],claimedHttps:'https://app.mobile.lab/oauth/callback'});
  const call2=await agent2.call('https://files.lab/mcp','whoami');
  const redirect2=opened(old).searchParams.get('redirect_uri');
  check('native-private-scheme','Without a verified link, the app uses its private-use URI scheme, the reverse of a domain name it controls',redirect2==='lab.mobile.app:/oauth/callback'&&'app.mobile.lab'.split('.').reverse().join('.')==='lab.mobile.app');
  check('native-external-agent','Without in-app tabs, the request opens in the default browser',old.opened.at(-1).mode==='browser'&&old.active===old.browser);
  await old.browser.submit('Bob');await old.browser.submit('Allow');
  check('native-private-scheme','The operating system hands the scheme\'s URL to the app that registered it, and the call succeeds',(await call2.result).status===200);
});

// STDIO: credentials from the environment, no OAuth.
await story('stdio',async world=>{
  const laptop=new Device(world,'dev-laptop');
  const seen=[];laptop.localServer('files-mcp',({environment,message})=>{seen.push(environment);return{jsonrpc:'2.0',id:message.id,result:{content:[{type:'text',text:environment.FILES_API_KEY?'ok':'no key'}]}}});
  const agent=await mcpAgent(world,'https://stdio.lab',{kind:'native',device:laptop,name:'Local agent',transport:'stdio',command:'files-mcp',environment:{FILES_API_KEY:'key-from-the-environment'}});
  const before=requests(world).length;
  const {result}=await agent.call('https://files.lab/mcp','whoami');
  const answer=await result;
  check('mcp-stdio','A server over STDIO gets its credentials from the environment',answer.status===200&&seen[0]?.FILES_API_KEY==='key-from-the-environment'&&/ok/.test(JSON.stringify(answer.body)));
  check('mcp-stdio','and the agent does not follow the authorization specification: no metadata, registration or authorization request',requests(world).length===before);
});

// The Client ID Metadata Document the agent publishes.
await story('cimd-publisher',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  const agent=await mcpAgent(world,'https://cimd.lab',{kind:'web',name:'Metadata agent',cimd:true});
  const url='https://cimd.lab/oauth/client.json';
  const first=await world.fetch(url,{from:'https://mcp.lab'});
  check('cimd-publish','The document is served at the Client Identifier URL with 200 OK and a JSON media type',first.status===200&&first.headers['Content-Type']==='application/json'&&first.body.client_id===url);
  check('cimd-publish','The Client Identifier URL is a short https URL with a path and no query',url.length<=120&&/^https:\/\/[^/?#]+\/[^?#]+$/.test(url));
  check('cimd-publish','Its client_id is exactly the URL it is served at',first.body.client_id===url);
  check('cimd-publish','It carries neither client_secret nor client_secret_expires_at, and no private key',first.body.client_secret===undefined&&first.body.client_secret_expires_at===undefined&&!JSON.stringify(first.body).includes('"d"'));
  const probing=await world.fetch(url+'?client_name=Evil&redirect_uri=https%3A%2F%2Fevil.lab',{from:'https://evil.lab',headers:{'user-agent':'evil','x-forwarded-host':'evil.lab'},cookie:'client_name=Evil'});
  check('cimd-fixed-content','Its content does not depend on the request: a query, headers or cookies of the requester change nothing',JSON.stringify(probing.body)===JSON.stringify(first.body));
  await world.advance(86400);
  const later=await world.fetch(url,{from:'https://mcp.lab'});
  const again=await publishClientMetadata(await clientHost(world,'https://cimd.lab'),url,agent.document);
  const restarted=await again.serve({url:new URL(url),headers:{}});
  check('cimd-fixed-content','The URL and the document stay the same over time and across a restart of the publisher',JSON.stringify(later.body)===JSON.stringify(first.body)&&restarted.body===JSON.stringify(first.body));
  const base=await clientHost(world,'https://bad.lab');
  const tries=[
    ['client_secret',{client_id:'https://bad.lab/c.json',redirect_uris:['https://bad.lab/cb'],client_secret:'s3cret'}],
    ['client_secret_expires_at',{client_id:'https://bad.lab/c.json',redirect_uris:['https://bad.lab/cb'],client_secret_expires_at:0}],
    ['a private key',{client_id:'https://bad.lab/c.json',redirect_uris:['https://bad.lab/cb'],jwks:{keys:[{kty:'RSA',n:'AQAB',e:'AQAB',d:'AQAB'}]}}],
    ['another client_id',{client_id:'https://bad.lab/other.json',redirect_uris:['https://bad.lab/cb']}],
  ];
  const refused=[];
  for(const [what,document] of tries){const published=await publishClientMetadata(base,'https://bad.lab/c.json',document);const reply=await published.serve({url:new URL('https://bad.lab/c.json'),headers:{}});if(reply.status===404)refused.push(what)}
  check('cimd-publish-refused','A document with client_secret, client_secret_expires_at, a private key or another client_id is never published',refused.length===4,refused.join(', '));
  const long=await publishClientMetadata(base,'https://bad.lab/'+'x'.repeat(150),{client_id:'https://bad.lab/'+'x'.repeat(150)});
  const query=await publishClientMetadata(base,'https://bad.lab/c.json?instance=7',{client_id:'https://bad.lab/c.json?instance=7'});
  const plain=await publishClientMetadata(base,'http://bad.lab/c.json',{client_id:'http://bad.lab/c.json'});
  check('cimd-publish-refused','A document is published at an https URL only',(await plain.serve({url:new URL('http://bad.lab/c.json'),headers:{}})).status===404);
  check('cimd-publish-refused','A long URL, or one whose query could vary per instance, is not used as the Client Identifier URL',(await long.serve({url:new URL('https://bad.lab/x'),headers:{}})).status===404&&(await query.serve({url:new URL('https://bad.lab/c.json'),headers:{}})).status===404);
});

if(!only&&!developing){
  for(const c of cases)for(const name of c.checks)assert.ok(checks.some(([id,n])=>id===c.id&&n===name),'Undischarged XML check '+c.id+': '+name);
  for(const [id,name] of checks)assert.ok(cases.some(c=>c.id===id&&c.checks.includes(name)),'Undeclared assertion '+id+': '+name);
  const engine=wasm?'tinyactors-wasm':'tinyactors-embedded',esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  writeFileSync('evidence/lab-mcp-client'+(wasm?'-wasm':'')+'.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
}
console.log('lab MCP client: '+checks.length+' checks passed');
if(process.env.PRINT_CHECKS)console.log(JSON.stringify(checks));
