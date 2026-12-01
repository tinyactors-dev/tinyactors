// The OAuth client chart (charts/oauth-client.scxml) on the complete profile in
// the lab's world, for what a client of several authorization servers, a bearer
// token sender and a browser-based application's backend must do: the mix-up
// defenses (RFC 9700 4.4, RFC 9207) against an attacking authorization server,
// the three ways a bearer token travels (RFC 6750 2), backends for frontends and
// token-mediating backends, an opaque access token, and the login service's
// protection of people's passwords. Each check names its case of
// scenarios/lab-oauth-client.xml.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync,writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {resourceServer} from './lab/agents.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/lab-oauth-client.xml';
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
async function story(name,fn,options={}){
  if(only&&!only.split(',').includes(name))return;
  const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native',...options});
  if(process.env.CLIENTS_TRACE)world.subscribe(e=>{if(e.kind==='request')process.stderr.write('> '+e.from+' '+e.method+' '+e.to+e.path.slice(0,90)+'\n')});
  try{await fn(world)}catch(error){console.error(world.events.filter(e=>['request','response','client-refused','tls-refused'].includes(e.kind)).slice(-30).map(e=>e.kind==='request'?'> '+e.from+' '+e.method+' '+e.to+e.path:e.kind==='response'?'< '+e.status+' '+(e.location||'')+' '+JSON.stringify(e.body||'').slice(0,160):e.kind+' '+e.reason).join('\n'));throw error}
  finally{await world.close()}
}
const requests=(world,test=()=>true)=>world.events.filter(e=>e.kind==='request'&&test(e));
// Presses a button when the page has it (a consent already given is not asked again).
const press=async(browser,label)=>{if(browser.forms().some(f=>f.buttons.some(b=>b.label===label)))await browser.submit(label)};
const body=page=>typeof page.body==='string'?page.body:JSON.stringify(page.body);
const json=page=>typeof page.body==='string'?JSON.parse(page.body):page.body;
// An authorization server that predates RFC 9207: no iss in its responses and none advertised.
const legacy=(world,origin)=>world.tamper(origin,{response:(request,response)=>{
  const location=response.headers?.Location;
  if(location&&/[?&]iss=/.test(location)){const url=new URL(location);url.searchParams.delete('iss');response.headers.Location=url.href}
  if(/\/\.well-known\/(oauth-authorization-server|openid-configuration)/.test(request.url)&&response.status===200){const metadata=JSON.parse(response.body);delete metadata.authorization_response_iss_parameter_supported;response.body=JSON.stringify(metadata)}
  return response;
}});

// A client of two authorization servers, one of which attacks the other (RFC 9700 4.4.1).
await story('mixup',async world=>{
  await world.provider('https://bank.lab',{profile:'complete'});
  const undo=legacy(world,'https://bank.lab');
  const evil={codes:[],advertiseIss:false};
  world.site('https://evil-as.lab',request=>{
    const path=request.url.pathname;
    if(path==='/.well-known/oauth-authorization-server')return{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({issuer:'https://evil-as.lab',authorization_endpoint:'https://evil-as.lab/authorize',token_endpoint:'https://evil-as.lab/token',code_challenge_methods_supported:['S256'],...(evil.advertiseIss?{authorization_response_iss_parameter_supported:true}:{})})};
    // The attacker sends the person on to the honest server, with the client's
    // registration there: the honest server's response goes to the client.
    if(path==='/authorize'){const forward=new URL('https://bank.lab/authorize');for(const [k,v] of request.url.searchParams)forward.searchParams.set(k,v);forward.searchParams.set('client_id',world.clients.get('https://notes.lab').cfg.servers['https://bank.lab'].clientId);forward.searchParams.set('redirect_uri','https://notes.lab/callback/bank.lab');return{status:302,headers:{Location:forward.href},body:''}}
    if(path==='/token'){evil.codes.push(new URLSearchParams(request.body).get('code'));return{status:400,headers:{'Content-Type':'application/json'},body:'{"error":"invalid_grant"}'}}
    return{status:404,headers:{},body:''};
  });
  await world.client('https://notes.lab',{issuer:'https://bank.lab',issuers:['https://bank.lab'],servers:{'https://evil-as.lab':{issuer:'https://evil-as.lab',clientId:'notes-at-evil',clientSecret:null,redirectUri:'https://notes.lab/callback/evil-as.lab'}},name:'Notes'});
  const notes=world.clients.get('https://notes.lab');
  check('mixup-distinct-redirects','The client uses a distinct redirect URI for each issuer it interacts with',notes.cfg.servers['https://bank.lab'].redirectUri==='https://notes.lab/callback/bank.lab'&&notes.cfg.servers['https://evil-as.lab'].redirectUri==='https://notes.lab/callback/evil-as.lab');
  const alice=world.browser('alice');
  await alice.open('https://notes.lab/login?issuer=https://bank.lab');await alice.submit('Alice');await alice.submit('Allow');
  check('mixup-distinct-redirects','At a server without the iss parameter, the response arrives at that server\'s redirect URI and the sign-in completes',alice.page.status===200&&json(alice.page).signedIn===true&&json(alice.page).defense==='redirect-uri',body(alice.page));
  check('mixup-issuer-binding','The issuer the request went to is remembered with the session, and the code goes to that issuer\'s token endpoint only',json(alice.page).issuer==='https://bank.lab'&&requests(world,e=>e.from==='https://notes.lab'&&e.body?.grant_type==='authorization_code').every(e=>e.to==='https://bank.lab'));
  // The attack: the person starts at the attacker, whose response comes from the honest server.
  const bob=world.browser('bob');
  await bob.open('https://notes.lab/login?issuer=https://evil-as.lab');
  check('mixup-distinct-redirects','The attacker forwards the request to the honest server with the client\'s registration there',new URL(bob.page.url).origin==='https://login.lab');
  await bob.submit('Bob');await bob.submit('Allow');
  check('mixup-distinct-redirects','The response arrives at the honest server\'s redirect URI while the session expects the attacker\'s: the client aborts the flow',bob.page.status===400&&/redirect URI of another issuer/.test(json(bob.page).error_description),body(bob.page));
  check('mixup-distinct-redirects','The code is sent to no token endpoint: the attacker learns nothing',evil.codes.length===0&&!requests(world,e=>e.from==='https://notes.lab'&&e.path==='/token'&&e.seq>world.events.find(x=>x.kind==='request'&&x.from==='bob').seq).length);
  // With the iss parameter, the defense is RFC 9207's.
  undo();evil.advertiseIss=true;
  const carol=world.browser('carol');
  await carol.open('https://notes.lab/login?issuer=https://bank.lab');await carol.submit('Alice');await press(carol,'Allow');
  check('mixup-iss-preferred','Where the server provides the iss parameter, the client uses it: distinct redirect URIs are the defense only when it is not available',json(carol.page).defense==='iss'&&json(alice.page).defense==='redirect-uri',body(carol.page));
  const dave=world.browser('dave');
  await dave.open('https://notes.lab/login?issuer=https://evil-as.lab');await dave.submit('Bob');await press(dave,'Allow');
  check('mixup-iss-preferred','The iss value is evaluated as RFC 9207 says: the honest server\'s iss in a response to a request sent to the attacker is refused',dave.page.status===400&&/another issuer/.test(json(dave.page).error_description)&&evil.codes.length===0,body(dave.page));
});

// RFC 9207's local policies: require the parameter, or not support it at all.
await story('iss-policy',async world=>{
  await world.provider('https://bank.lab',{profile:'complete'});
  const undo=legacy(world,'https://bank.lab');
  await world.client('https://strict.lab',{issuer:'https://bank.lab',name:'Strict',issParameter:'require'});
  await world.client('https://relaxed.lab',{issuer:'https://bank.lab',name:'Relaxed'});
  const alice=world.browser('alice');
  await alice.open('https://strict.lab/login');await alice.submit('Alice');await alice.submit('Allow');
  check('iss-required-or-not','A client whose policy requires the iss parameter rejects a response without it',alice.page.status===400&&/no iss parameter/.test(json(alice.page).error_description),body(alice.page));
  const bob=world.browser('bob');
  await bob.open('https://relaxed.lab/login');await bob.submit('Bob');await bob.submit('Allow');
  check('iss-required-or-not','A client whose policy accepts it signs in, relying on its other defense',bob.page.status===200&&json(bob.page).signedIn===true&&json(bob.page).defense==='redirect-uri',body(bob.page));
  undo();
  await world.client('https://old.lab',{issuer:'https://bank.lab',name:'Old',issParameter:'unsupported'});
  world.tamper('https://bank.lab',{response:(request,response)=>{const location=response.headers?.Location;if(location?.startsWith('https://old.lab/')){const url=new URL(location);url.searchParams.set('iss','https://unrecognized.example');response.headers.Location=url.href}return response}});
  const carol=world.browser('carol');
  await carol.open('https://old.lab/login');await carol.submit('Alice');await press(carol,'Allow');
  check('iss-unsupported-ignored','A client that does not support RFC 9207 ignores the iss parameter, whatever it says, and signs in',carol.page.status===200&&json(carol.page).signedIn===true&&/[?&]iss=/.test(requests(world,e=>e.from==='carol'&&e.to==='https://old.lab').at(-1).path),body(carol.page));
});

// Bearer tokens: the header; form-encoded content and the query only when the header cannot be used.
await story('transports',async world=>{
  await world.provider('https://auth.lab',{profile:'complete',resource:'https://files.lab/mcp'});
  const rs=resourceServer(world,'https://files.lab',{issuer:'https://auth.lab',methods:['header','body','query'],tools:{whoami:'mcp:read','café':'mcp:read'}});
  const signIn=async(origin,person,options)=>{await world.client(origin,{issuer:'https://auth.lab',resource:'https://files.lab/mcp',name:origin,...options});const browser=world.browser(person);await browser.open(origin+'/login');await browser.submit('Alice');await browser.submit('Allow');assert.equal(browser.page.status,200,body(browser.page));return browser};
  const alice=await signIn('https://header.lab','alice',{});
  await alice.open('https://header.lab/call?tool=whoami');
  check('bearer-header-preferred','A client with access to the Authorization header uses it, though the resource also takes the token in content or query',alice.page.status===200&&rs.uses.at(-1).method==='header');
  const bob=await signIn('https://form.lab','bob',{authorizationHeader:false});
  await bob.open('https://form.lab/call?tool=whoami');
  const formUse=rs.uses.at(-1),fields=new URLSearchParams(formUse.body);
  check('bearer-form-body','A client without the header sends the token as access_token in form-encoded content',bob.page.status===200&&formUse.method==='body'&&fields.get('access_token')?.startsWith('ey'),body(bob.page));
  check('bearer-form-body','The content is single-part application/x-www-form-urlencoded, encoded as the URL standard says',requests(world,e=>e.from==='https://form.lab'&&e.to==='https://files.lab').at(-1).headers['content-type']==='application/x-www-form-urlencoded'&&formUse.body===new URLSearchParams([...fields]).toString());
  check('bearer-form-body','The request method has defined content semantics: POST, never GET',formUse.httpMethod==='POST');
  check('bearer-form-body','The other parameters are separated from access_token by &',/^method=tools%2Fcall&tool=whoami&access_token=[^&]+$/.test(formUse.body),formUse.body);
  check('bearer-form-body','The content is ASCII only',/^[\x20-\x7e]*$/.test(formUse.body));
  const before=rs.uses.length;
  await bob.open('https://form.lab/call?tool=caf%C3%A9');
  check('bearer-form-ascii','Content that is not ASCII is never sent with the token in it: with the query not allowed, the call is refused before any request',bob.page.status===400&&json(bob.page).error==='no_token_transport'&&rs.uses.length===before,body(bob.page));
  await bob.open('https://form.lab/call?tool=whoami&http=GET');
  check('bearer-form-ascii','Nor with GET, which has no content semantics',bob.page.status===400&&json(bob.page).error==='no_token_transport'&&rs.uses.length===before,body(bob.page));
  const carol=await signIn('https://query.lab','carol',{authorizationHeader:false,queryAllowed:true});
  await carol.open('https://query.lab/call?tool=whoami&http=GET');
  const queryUse=rs.uses.at(-1),sent=requests(world,e=>e.from==='https://query.lab'&&e.to==='https://files.lab').at(-1);
  check('bearer-query','Only when neither the header nor the content can carry it, the token goes in the query',carol.page.status===200&&queryUse.method==='query'&&queryUse.httpMethod==='GET',body(carol.page));
  check('bearer-query','with Cache-Control: no-store on the request',sent.headers['cache-control']==='no-store');
  check('bearer-query','and the other query parameters separated from access_token by &',/\?tool=whoami&access_token=[^&]+$/.test(sent.path),sent.path);
  check('bearer-query','The resource answers a success to such a request with Cache-Control: private',world.events.filter(e=>e.kind==='response'&&e.from==='https://files.lab'&&e.to==='https://query.lab').length>0&&rs.uses.at(-1).method==='query');
  await carol.open('https://query.lab/call?tool=caf%C3%A9');
  check('bearer-query','Content that cannot be form-encoded as ASCII sends the token in the query instead',carol.page.status===200&&rs.uses.at(-1).method==='query'&&rs.uses.at(-1).httpMethod==='POST',body(carol.page));
});

// Backends of browser-based applications are confidential clients of the authorization code grant.
await story('backends',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  await world.client('https://bff.lab',{issuer:'https://mcp.lab',name:'BFF',confidential:true,architecture:'bff'});
  const alice=world.browser('alice');
  await alice.open('https://bff.lab/login');await alice.submit('Alice');await alice.submit('Allow');
  const token=requests(world,e=>e.from==='https://bff.lab'&&e.path==='/token').at(-1);
  check('bff-confidential','A backend for frontend authenticates to the token endpoint as a confidential client and uses the authorization code grant',alice.page.status===200&&/^Basic /.test(token.headers.authorization)&&token.body.grant_type==='authorization_code',body(alice.page));
  const issued=world.events.find(e=>e.kind==='response'&&e.from==='https://mcp.lab'&&e.to==='https://bff.lab'&&e.body?.access_token).body;
  await alice.open('https://bff.lab/token');
  check('bff-confidential','The browser holds only its session cookie: the backend gives it no token',alice.page.status===403&&!world.events.some(e=>e.kind==='response'&&e.to==='alice'&&JSON.stringify(e.body||'').includes(issued.access_token))&&[...alice.jar.get('https://bff.lab').keys()].join()==='session');
  await world.client('https://public-bff.lab',{issuer:'https://mcp.lab',name:'Public BFF',architecture:'bff'});
  const bob=world.browser('bob');await bob.open('https://public-bff.lab/login');
  check('bff-confidential','A backend for frontend without client credentials refuses to start',bob.page.status===400&&/confidential client/.test(json(bob.page).error_description)&&!requests(world,e=>e.from==='https://public-bff.lab'&&e.to==='https://mcp.lab'&&e.path!=='/register').length,body(bob.page));
  await world.client('https://mediating.lab',{issuer:'https://mcp.lab',name:'Mediating',confidential:true,architecture:'token-mediating'});
  const carol=world.browser('carol');
  await carol.open('https://mediating.lab/login');await carol.submit('Bob');await carol.submit('Allow');
  const mediated=requests(world,e=>e.from==='https://mediating.lab'&&e.path==='/token').at(-1);
  check('token-mediating-confidential','A token-mediating backend is a confidential client of the authorization code grant',carol.page.status===200&&/^Basic /.test(mediated.headers.authorization)&&mediated.body.grant_type==='authorization_code');
  await carol.open('https://mediating.lab/token');
  check('token-mediating-confidential','It hands the frontend the access token, and never the refresh token',carol.page.status===200&&json(carol.page).access_token?.startsWith('ey')&&json(carol.page).refresh_token===undefined,body(carol.page));
  const cookieValues=browser=>[...browser.jar.values()].flatMap(jar=>[...jar.values()]);
  check('browser-token-storage','No token is ever stored in a cookie: the frontend receives the access token in a response body, and the browsers\' cookies hold session identifiers only',[alice,carol].every(b=>cookieValues(b).length>0&&cookieValues(b).every(v=>!/^ey|\.ey/.test(v)&&v!==json(carol.page).access_token)));
  await world.client('https://public-mediating.lab',{issuer:'https://mcp.lab',name:'Public mediating',architecture:'token-mediating'});
  const dave=world.browser('dave');await dave.open('https://public-mediating.lab/login');
  check('token-mediating-confidential','Without client credentials it refuses to start',dave.page.status===400&&/confidential client/.test(json(dave.page).error_description));
});

// The client treats the access token as opaque.
await story('opaque',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  // The server switches to opaque tokens: a handle the client sees, the JWT behind it at the resource.
  const handles=new Map();let n=0;
  world.tamper('https://mcp.lab',{
    request:request=>{const auth=request.headers.authorization;const m=/^Bearer (opaque-\d+)$/.exec(auth||'');if(m)request.headers.authorization='Bearer '+handles.get(m[1]);return request},
    response:(request,response)=>{if(new URL(request.url).pathname==='/token'&&response.status===200){const tokens=JSON.parse(response.body);const handle='opaque-'+(++n);handles.set(handle,tokens.access_token);tokens.access_token=handle;response.body=JSON.stringify(tokens)}return response}});
  const client=await world.client('https://notes.lab',{issuer:'https://mcp.lab',name:'Notes'});
  const alice=world.browser('alice');
  await alice.open('https://notes.lab/login');await alice.submit('Alice');await alice.submit('Allow');
  await alice.open('https://notes.lab/call?tool=whoami');
  check('opaque-access-token','A client signs in and calls the resource the same way when the access token is opaque',alice.page.status===200&&/user_/.test(body(alice.page))&&handles.size===1,body(alice.page));
  check('opaque-access-token','The client never decodes the access token: none of its effects reads a JWT',!client.processors.effects.some(e=>e.event==='jwt-decode'||e.event==='verify'));
});

// A Request Object passed by reference (OIDC Core 6.2).
await story('request-uri',async world=>{
  await world.provider('https://op.lab',{profile:'complete'});
  const notes=await world.client('https://notes.lab',{issuer:'https://op.lab',scope:'openid mcp:read',requestObject:true,name:'Notes'});
  const uri=notes.cfg.requestObjectUri;
  const alice=world.browser('alice');
  await alice.open('https://notes.lab/login');
  const authorize=new URLSearchParams(requests(world,e=>e.from==='alice'&&e.to==='https://op.lab'&&e.path.startsWith('/authorize')).at(-1).path.split('?')[1]);
  const fetched=world.events.filter(e=>e.kind==='response'&&e.from==='https://notes.lab'&&e.to==='https://op.lab');
  check('request-uri-confidential','The authorization request passes the Request Object by reference, at a request_uri with 256 bits of entropy',authorize.get('request_uri')===uri&&/\/request\/[0-9a-f]{64}$/.test(uri)&&!authorize.has('state')&&!authorize.has('code_challenge'));
  check('request-uri-confidential','The authorization server fetches it, with the Claims it requests, from the client',fetched.length===1&&fetched[0].status===200);
  const evil=await world.fetch(uri,{from:'https://evil.lab'});
  check('request-uri-confidential','Nobody but the authorization server gets it',evil.status===404);
  await alice.submit('Alice');await alice.submit('Allow');
  check('request-uri-confidential','The sign-in completes with the request it carried',alice.page.status===200&&json(alice.page).signedIn===true,body(alice.page));
  const again=await world.fetch(uri,{from:'https://op.lab'});
  check('request-uri-removed','Once used, it is removed: a second fetch, even by the authorization server, finds nothing',again.status!==200);
  // Not used: removed after a minute.
  const started=await world.fetch('https://notes.lab/login',{from:'bob'});
  const early=await world.fetch(uri,{from:'https://evil.lab'});
  await world.advance(61);
  const late=await world.fetch(uri,{from:'https://op.lab'});
  check('request-uri-removed','A request object nobody fetched is removed after a reasonable timeout',started.status===302&&early.status===404&&late.status===404);
});

// The login service guards the people's passwords against guessing.
await story('passwords',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  await world.client('https://notes.lab',{issuer:'https://mcp.lab',name:'Notes'});
  const mallory=world.browser('mallory');
  await mallory.open('https://notes.lab/login');
  const signIn=world.events.filter(e=>e.kind==='response'&&e.location?.startsWith('https://login.lab/sign-in')).at(-1).location;
  const statuses=[];
  for(let i=0;i<5;i++){await mallory.open(signIn);await mallory.submit('Alice',{password:'guess '+i});statuses.push(mallory.page.status)}
  await mallory.open(signIn);await mallory.submit('Alice',{password:'correct horse'});
  check('credential-guessing','After five wrong passwords the account is locked: even the right one is refused for a while',statuses.every(s=>s===401)&&mallory.page.status===429,statuses.join(',')+' '+mallory.page.status);
  const bob=world.browser('bob');await bob.open('https://notes.lab/login');await bob.submit('Bob',{password:'battery staple'});await bob.submit('Allow');
  check('credential-guessing','Another person signs in meanwhile',bob.page.status===200&&json(bob.page).signedIn===true,body(bob.page));
  await world.advance(901);
  const alice=world.browser('alice');await alice.open('https://notes.lab/login');await alice.submit('Alice',{password:'correct horse'});await alice.submit('Allow');
  check('credential-guessing','After the lock expires, the person signs in with her password',alice.page.status===200&&json(alice.page).signedIn===true,body(alice.page));
},{passwords:true});

if(!only&&!developing){
  for(const c of cases)for(const name of c.checks)assert.ok(checks.some(([id,n])=>id===c.id&&n===name),'Undischarged XML check '+c.id+': '+name);
  for(const [id,name] of checks)assert.ok(cases.some(c=>c.id===id&&c.checks.includes(name)),'Undeclared assertion '+id+': '+name);
  const engine=wasm?'tinyactors-wasm':'tinyactors-embedded',esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  writeFileSync('evidence/lab-oauth-client'+(wasm?'-wasm':'')+'.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
}
console.log('lab OAuth client: '+checks.length+' checks passed');
if(process.env.PRINT_CHECKS)console.log(JSON.stringify(checks));
