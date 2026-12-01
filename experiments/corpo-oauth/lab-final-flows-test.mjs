// The final flows' client sides in the lab's world: a television that uses the
// device authorization grant (RFC 8628) against a provider over the simulated
// network, with a person who approves on their phone; a single-page application
// whose service worker keeps its tokens away from the window (OAuth 2.1 7.6,
// browser-based apps); and an MCP client over WebSocket. Each check names its
// case of scenarios/lab-final-flows.xml.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync,writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {deviceClient,DEVICE_GRANT} from './lab/device-client.mjs';
import {singlePageApp,exposes,PERSISTENT_SHARED} from './lab/browser-frontend.mjs';
import {websocketServer,websocketAgent} from './lab/websocket.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/lab-final-flows.xml';
const developing=process.env.FINAL_DEV==='1';
if(!developing)execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=developing?[]:JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const wasm=process.env.LAB_ENGINE==='wasm';
const tinyactors=await import(wasm?'@tinyactors/wasm':'@tinyactors/node');
const chartFiles=readdirSync('charts').filter(n=>n.endsWith('.scxml'));
const image=await compileImage(tinyactors,chartFiles,path=>readFileSync(path,'utf8'));
const checks=[];
const check=(id,name,value,detail='')=>{assert.ok(value,id+': '+name+' '+detail);checks.push([id,name])};
const only=process.argv[2];
async function story(name,fn,options={}){
  if(only&&!only.split(',').includes(name))return;
  const world=new World({tinyactors,image:options.image||image,datamodel:process.env.LAB_DATAMODEL||'native'});
  if(process.env.FINAL_TRACE)world.subscribe(e=>{if(['effect','reply','log','done','spawn'].includes(e.kind))process.stderr.write(e.party+' '+e.kind+' '+(e.chart||'')+' '+(e.session||'')+' '+(e.event||e.message||'')+' '+JSON.stringify(e.data||'').slice(0,200)+'\n')});
  try{await fn(world)}catch(error){console.error(world.events.filter(e=>['request','response','client-refused','tls-refused'].includes(e.kind)).slice(-30).map(e=>e.kind==='request'?'> '+e.from+' '+e.method+' '+e.to+e.path:e.kind==='response'?'< '+e.status+' '+(e.location||'')+' '+JSON.stringify(e.body||'').slice(0,160):e.kind+' '+e.reason).join('\n'));throw error}
  finally{await world.close()}
}
// Moves the world's clock, then lets every party finish what the moment started
// (a poll in flight reaches the provider before the clock moves again).
async function tick(world,seconds){await world.advance(seconds);for(const host of world.clientHosts||[])await host.settle({timeoutMs:30000});for(const provider of world.providers.values())await provider.host.settle({timeoutMs:30000})}
const json=page=>typeof page.body==='string'?JSON.parse(page.body):page.body;
const body=page=>typeof page.body==='string'?page.body:JSON.stringify(page.body);

// ---------------- A television and the device authorization grant ----------------
await story('device',async world=>{
  await world.provider('https://corpo.lab',{profile:'complete'});
  const tv=await deviceClient(world,'tv',{issuer:'https://corpo.lab'});
  check('lab-device-grant','The television registers at the provider as a public client of the device grant',tv.registered.status===201&&tv.registered.body.grant_types.includes(DEVICE_GRANT),JSON.stringify(tv.registered.body));
  const screen=await tv.start();
  const asked=tv.requests().map(r=>r.method+' '+r.to+r.path.split('?')[0]);
  check('lab-device-grant','It finds the device authorization endpoint in the metadata and asks it for a code',asked.includes('GET https://corpo.lab/.well-known/oauth-authorization-server')&&asked.includes('POST https://corpo.lab/device_authorization'),JSON.stringify(asked));
  check('lab-device-grant','The television shows a user code and the verification URI',screen.status===200&&/^[A-Z]{4}-[A-Z]{4}$/.test(screen.body.userCode)&&screen.body.verificationUri==='https://corpo.lab/device',JSON.stringify(screen));
  await tick(world,5);
  const pending=await tv.status();
  check('lab-device-grant','While nobody has approved, it polls at the interval and keeps waiting',pending.body.status==='pending'&&pending.body.polls>=1,JSON.stringify(pending.body));
  // Alice, on her phone, types the code shown on the television.
  const phone=world.browser('alice-phone');
  await phone.open('https://corpo.lab/device');
  check('lab-device-grant','The verification page asks for the code',phone.page.status===200&&/Enter the code/.test(body(phone.page)));
  await phone.submit('Continue',{user_code:screen.body.userCode.toLowerCase()});
  await phone.submit('Alice');
  check('lab-device-grant','After she signs in, the page names the television and shows the code to compare',phone.page.status===200&&body(phone.page).includes('Living room TV')&&body(phone.page).includes(screen.body.userCode),body(phone.page).slice(0,300));
  await phone.submit('Allow');
  check('lab-device-grant','She approves on her phone',phone.page.status===200&&/Device connected/.test(body(phone.page)),body(phone.page).slice(0,200));
  for(let i=0;i<4;i++)await tick(world,5);
  const done=await tv.status();
  check('lab-device-grant','The television\'s next poll gets the access token',done.body.status==='authorized'&&done.body.scope==='mcp:read',JSON.stringify(done.body));
  const called=await tv.call();
  check('lab-device-grant','The television calls the protected resource with it',called.status===200,JSON.stringify(called));
  check('lab-device-grant','No browser ran on the television: the person used another device',!world.browsers.get('tv')?.history.length);
});

await story('device-slow-down',async world=>{
  await world.provider('https://corpo.lab',{profile:'complete'});
  const tv=await deviceClient(world,'tv',{issuer:'https://corpo.lab'});
  const screen=await tv.start();
  // A provider that asks for slower polling (RFC 8628 3.5), the way an overloaded one would.
  let slowed=0;const undo=world.tamper('https://corpo.lab',{response:(request,response)=>{if(request.url.endsWith('/token')&&slowed<1){slowed++;return{status:400,headers:{'Content-Type':'application/json'},body:JSON.stringify({error:'slow_down'})}}return response}});
  await tick(world,5);
  const slow=await tv.status();
  check('lab-device-slow-down','After slow_down the television polls 5 seconds slower',slow.body.slowDowns===1&&slow.body.interval===10,JSON.stringify(slow.body));
  undo();
  const before=tv.requests().filter(r=>r.path==='/token').length;
  await tick(world,5);
  const between=tv.requests().filter(r=>r.path==='/token').length;
  await tick(world,5);
  const after=tv.requests().filter(r=>r.path==='/token').length;
  check('lab-device-slow-down','At the longer interval: no poll 5 seconds later, one 10 seconds later',between===before&&after===before+1,JSON.stringify([before,between,after]));
  const phone=world.browser('bob-phone');
  await phone.open(screen.body.verificationUriComplete);await phone.submit('Bob');await phone.submit('Deny');
  for(let i=0;i<3;i++)await tick(world,10);
  const denied=await tv.status();
  check('lab-device-slow-down','When the person denies, the television stops polling with access denied',denied.body.status==='denied',JSON.stringify(denied.body));
});

await story('device-expired',async world=>{
  await world.provider('https://corpo.lab',{profile:'complete'});
  const tv=await deviceClient(world,'tv',{issuer:'https://corpo.lab'});
  await tv.start();
  for(let i=0;i<13;i++)await tick(world,50);
  const expired=await tv.status();
  check('lab-device-expired','Nobody approves: when the device code expires the television stops with expired_token',expired.body.status==='expired',JSON.stringify(expired.body));
});

await story('device-strict',async world=>{
  await world.provider('https://strict.lab',{profile:'oauth21'});
  const tv=await deviceClient(world,'tv',{issuer:'https://strict.lab'});
  const screen=await tv.start();
  const endpoint=await world.fetch('https://strict.lab/device_authorization',{method:'POST',from:'tv',form:{client_id:'x'}});
  check('lab-device-strict','A provider whose profile does not offer the grant refuses the registration and has no device endpoint: the television reports it cannot connect',tv.registered.status===400&&screen.status===502&&/no device authorization endpoint/.test(screen.body.reason)&&endpoint.status===404,JSON.stringify([tv.registered.status,screen.body,endpoint.status]));
});

// ---------------- A single-page application whose service worker holds the tokens ----------------
// The mutant: the same worker chart storing the tokens in IndexedDB, which the window shares.
const mutantImage=()=>compileImage(tinyactors,chartFiles,path=>{const text=readFileSync(path,'utf8');if(path!=='charts/spa-service-worker.scxml')return text;const mutant=text.replaceAll("area:'worker-memory'","area:'indexeddb'");assert.notEqual(mutant,text,'the mutation applies');return mutant});
async function spaSignIn(world){
  await world.provider('https://corpo.lab',{profile:'complete'});
  const spa=await singlePageApp(world,'https://notes-spa.lab',{issuer:'https://corpo.lab'});
  const alice=world.browser('alice');
  await alice.open('https://notes-spa.lab/login');await alice.submit('Alice');await alice.submit('Allow');
  const tokens=spa.storage.areas['worker-memory'].get('tokens')||[...spa.storage.areas.indexeddb.values()].find(v=>v&&v.access_token);
  return{spa,alice,tokens,secrets:[tokens?.access_token,tokens?.refresh_token]};
}
await story('spa-worker',async world=>{
  const {spa,alice,tokens,secrets}=await spaSignIn(world);
  check('lab-spa-worker','The person signs in to the single-page application; the worker intercepts the redirect and exchanges the code',alice.page.status===200&&json(alice.page).signedIn===true&&typeof tokens?.access_token==='string',body(alice.page));
  check('lab-spa-worker','The worker keeps the tokens in its own memory, and in no storage shared with the window',spa.storage.areas['worker-memory'].has('tokens')&&PERSISTENT_SHARED.every(area=>!JSON.stringify([...spa.storage.areas[area].values()]).includes(tokens.access_token))&&!JSON.stringify([...spa.storage.areas.local.values(),...spa.storage.areas.session.values()]).includes(tokens.access_token));
  await alice.open('https://notes-spa.lab/call');
  check('lab-spa-worker','The window asks the worker to call the API; the worker attaches the token and the window gets the answer',alice.page.status===200&&json(alice.page).status===200,body(alice.page));
  const reached=await spa.inject();
  check('lab-spa-worker','A script injected into the window reads every storage the window can, its heap and its messages: no token, no code, no verifier',!exposes(reached,secrets)&&!JSON.stringify(reached).includes('code_verifier')&&reached.received.every(m=>m.type!=='navigate'||!/[?&]code=/.test(m.url)),JSON.stringify(reached).slice(0,300));
  check('lab-spa-worker','The worker\'s memory is out of the window\'s reach: the browser refuses it',reached.denied.every(([,result])=>result.ok===false&&result.error==='SecurityError'));
  const asked=await reached.postMessage({type:'get-token'});
  check('lab-spa-worker','Asking the worker for the token by message gets nothing',asked.length===1&&asked[0].type==='error'&&!exposes({storage:{},heap:{},received:asked},secrets),JSON.stringify(asked));
  spa.restart();
  await alice.open('https://notes-spa.lab/call');
  check('lab-spa-worker','The tokens were never persisted: after the browser restarts the application must sign in again',json(alice.page).status===401,body(alice.page));
});
await story('spa-worker-mutant',async world=>{
  const {spa,tokens,secrets}=await spaSignIn(world);
  const reached=await spa.inject();
  check('lab-spa-worker-mutant','A mutant worker that keeps the tokens in IndexedDB fails the check: the injected script reads them',typeof tokens?.access_token==='string'&&!spa.storage.areas['worker-memory'].has('tokens')&&exposes(reached,secrets),JSON.stringify(Object.keys(reached.storage.indexeddb)));
},{image:only&&!only.split(',').includes('spa-worker-mutant')?null:await mutantImage()});

// ---------------- MCP over WebSocket, an alternative transport ----------------
await story('mcp-websocket',async world=>{
  await world.provider('https://corpo.lab',{profile:'complete',resource:'https://tools.lab/mcp'});
  const tools=websocketServer(world,'https://tools.lab',{issuer:'https://corpo.lab',resource:'https://tools.lab/mcp'});
  const agent=await websocketAgent(world,'https://agent.lab',{issuer:'https://corpo.lab',server:'wss://tools.lab/mcp',resourceMetadata:'https://tools.lab/.well-known/oauth-protected-resource/mcp'});
  const first=await agent.call();
  const token=agent.requests().find(r=>r.path==='/token');
  check('lab-mcp-websocket','The agent finds the server\'s resource in its metadata, gets a token for that resource, and calls the tool over wss',first.status===200&&/over WebSocket/.test(first.body.result.content[0].text)&&token?.body?.resource==='https://tools.lab/mcp',JSON.stringify(first));
  check('lab-mcp-websocket','The token travels in the opening handshake\'s Authorization header, never in the URL',tools.handshakes.length===1&&tools.handshakes[0].authorization===true&&!/access_token|eyJ/.test(tools.handshakes[0].url)&&tools.handshakes[0].origin===undefined);
  const again=await agent.call();
  check('lab-mcp-websocket','Further calls use the open connection',again.status===200&&again.body.connection===first.body.connection&&tools.handshakes.length===1);
  await tick(world,301);
  const renewed=await agent.call();
  check('lab-mcp-websocket','A connection outlives no token: after the token expired the server closes it (1008), and the agent authorizes again and reconnects',renewed.status===200&&tools.closes.some(c=>c.code===1008)&&tools.handshakes.length===2&&agent.requests().filter(r=>r.path==='/token').length===2&&renewed.body.connection!==first.body.connection,JSON.stringify([renewed,tools.closes]));
  const big=await agent.call('x'.repeat(5000));
  check('lab-mcp-websocket','An oversized message closes the connection (1009)',big.status===502&&tools.closes.some(c=>c.code===1009),JSON.stringify(big));
});
await story('mcp-websocket-refusals',async world=>{
  await world.provider('https://corpo.lab',{profile:'complete',resource:'https://tools.lab/mcp'});
  const tools=websocketServer(world,'https://tools.lab',{issuer:'https://corpo.lab',resource:'https://tools.lab/mcp'});
  // A page elsewhere, in the person's browser: the browser adds its Origin to the handshake.
  const page=await websocketAgent(world,'https://evil.lab',{issuer:'https://corpo.lab',server:'wss://tools.lab/mcp',resourceMetadata:'https://tools.lab/.well-known/oauth-protected-resource/mcp',browserOrigin:'https://evil.lab'});
  const hijack=await page.call();
  check('lab-mcp-websocket-refusals','A handshake from a browser page of another origin is refused (Origin checked), even with a valid token',hijack.status===502&&tools.handshakes.length>=1&&tools.handshakes.every(h=>h.status===403),JSON.stringify([hijack,tools.handshakes]));
  const plain=await websocketAgent(world,'https://plain.lab',{issuer:'https://corpo.lab',server:'ws://tools.lab/mcp',resourceMetadata:'https://tools.lab/.well-known/oauth-protected-resource/mcp'});
  const before=tools.handshakes.length,unencrypted=await plain.call();
  check('lab-mcp-websocket-refusals','An unencrypted ws: URL is never opened: no token request and no handshake',unencrypted.status===502&&/unencrypted/.test(unencrypted.body.reason)&&tools.handshakes.length===before&&!plain.requests().some(r=>r.path!=='/register'),JSON.stringify(unencrypted));
  const query=await tools.handshake({url:'wss://tools.lab/mcp?access_token=eyJ.x.y',headers:{},from:'https://curious.lab'});
  check('lab-mcp-websocket-refusals','A token in the URL is refused',query.status===400);
  const ledger=websocketServer(world,'https://ledger.lab',{issuer:'https://corpo.lab',resource:'https://ledger.lab/mcp'});
  const confused=await websocketAgent(world,'https://confused.lab',{issuer:'https://corpo.lab',server:'wss://ledger.lab/mcp',resourceMetadata:'https://tools.lab/.well-known/oauth-protected-resource/mcp'});
  const wrongAudience=await confused.call();
  check('lab-mcp-websocket-refusals','A token for another resource is refused at the handshake (audience checked)',wrongAudience.status===502&&ledger.handshakes.length>=1&&ledger.handshakes.every(h=>h.status===401),JSON.stringify(ledger.handshakes));
  const impostor=world.hijack('https://tools.lab',()=>({status:200,headers:{},body:''}));
  const fresh=await websocketAgent(world,'https://fresh.lab',{issuer:'https://corpo.lab',server:'wss://tools.lab/mcp',resourceMetadata:'https://corpo.lab/.well-known/oauth-protected-resource/mcp'});
  const tls=await fresh.call();impostor();
  check('lab-mcp-websocket-refusals','A server whose certificate does not verify is not connected to',tls.status===502&&/TLS/.test(tls.body.reason),JSON.stringify(tls));
});

if(!only&&!developing){
  for(const c of cases)for(const name of c.checks)assert.ok(checks.some(([id,n])=>id===c.id&&n===name),'Undischarged XML check '+c.id+': '+name);
  for(const [id,name] of checks)assert.ok(cases.some(c=>c.id===id&&c.checks.includes(name)),'Undeclared assertion '+id+': '+name);
  const engine=wasm?'tinyactors-wasm':'tinyactors-embedded',esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  writeFileSync('evidence/lab-final-flows'+(wasm?'-wasm':'')+'.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
}
console.log('lab final flows: '+checks.length+' checks passed');
