// Token features across the lab's network (the tokens stream): the HTTP boundary
// of the provider (gateway.mjs) carries a DPoP header to the token chart and
// serves JSONP revocation, and the OAuth client chart (charts/oauth-client.scxml)
// keeps to its side of the token rules: it never parses an access token, sends it
// by one method only, and, as a client of two authorization servers, processes a
// response only from the issuer and the browser it sent the request with.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync,writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {createHash,createPrivateKey,createPublicKey,sign as rsaSign} from 'node:crypto';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {LabProcessors} from './lab/processors.mjs';
import {ActorHost} from './lab/actor-host.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/tokens-lab.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const tinyactors=await import(process.env.LAB_ENGINE==='wasm'?'@tinyactors/wasm':'@tinyactors/node');
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native'});
const checks=[];const check=(name,value,detail='')=>{assert.ok(value,name+' '+detail);checks.push(name)};
const b64=value=>Buffer.from(value).toString('base64url'),sha=value=>createHash('sha256').update(value).digest('base64url');
const key=(()=>{const privateKey=createPrivateKey(unsafeFixtureKeys.google),jwk=createPublicKey(privateKey).export({format:'jwk'});return{privateKey,jwk:{kty:'RSA',n:jwk.n,e:jwk.e}}})();
let jti=0;
const proof=(issuer,patch={})=>{const message=b64(JSON.stringify({typ:'dpop+jwt',alg:'RS256',jwk:key.jwk}))+'.'+b64(JSON.stringify({htm:'POST',htu:issuer+'/token',iat:world.now(),jti:'proof-'+(++jti),...patch}));return message+'.'+rsaSign('RSA-SHA256',Buffer.from(message),key.privateKey).toString('base64url')};
try{
  const BANK='https://bank.lab',MCP='https://mcp.lab';
  await world.provider(BANK,{profile:'complete'});
  await world.provider(MCP,{profile:'oauth21'});

  // ---- A legacy browser application at bank.lab: a public client run by the test. ----
  const LEGACY='https://legacy.lab',arrived=[];
  world.site(LEGACY,request=>{arrived.push(request.url);return{status:200,headers:{'Content-Type':'text/plain'},body:'ok'}});
  const registered=await world.fetch(BANK+'/register',{method:'POST',from:LEGACY,json:{client_name:'Legacy ledger',redirect_uris:[LEGACY+'/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token'],scope:'mcp:read'}});
  assert.equal(registered.status,201,JSON.stringify(registered.body));
  const clientId=registered.body.client_id,verifier='v'.repeat(20)+sha('legacy-verifier');
  const carol=world.browser('carol');
  await carol.open(BANK+'/authorize?'+new URLSearchParams({response_type:'code',client_id:clientId,redirect_uri:LEGACY+'/cb',scope:'mcp:read',state:'legacy-state',code_challenge:sha(verifier),code_challenge_method:'S256'}));
  await carol.submit('Alice');await carol.submit('Allow');
  const callback=arrived.at(-1);
  check('Through the HTTP boundary a query-mode authorization response carries the fragment guard',callback?.hash==='#_'&&callback.searchParams.get('state')==='legacy-state'&&callback.searchParams.get('iss')===BANK,String(callback));
  const exchanged=await world.fetch(BANK+'/token',{method:'POST',from:LEGACY,headers:{DPoP:proof(BANK)},form:{grant_type:'authorization_code',code:callback.searchParams.get('code'),redirect_uri:LEGACY+'/cb',code_verifier:verifier,client_id:clientId}});
  assert.equal(exchanged.status,200,JSON.stringify(exchanged.body));
  const metadata=(await world.fetch(BANK+'/.well-known/oauth-authorization-server',{from:LEGACY})).body;
  const noProof=await world.fetch(BANK+'/token',{method:'POST',from:LEGACY,form:{grant_type:'refresh_token',refresh_token:exchanged.body.refresh_token,client_id:clientId}});
  const formProof=await world.fetch(BANK+'/token',{method:'POST',from:LEGACY,form:{grant_type:'refresh_token',refresh_token:exchanged.body.refresh_token,client_id:clientId,dpop:proof(BANK)}});
  const renewed=await world.fetch(BANK+'/token',{method:'POST',from:LEGACY,headers:{DPoP:proof(BANK)},form:{grant_type:'refresh_token',refresh_token:exchanged.body.refresh_token,client_id:clientId}});
  check('The DPoP request header reaches the token chart: a public client\'s refresh token is bound to its key and refreshes only with a proof in that header',JSON.stringify(metadata.dpop_signing_alg_values_supported)==='["RS256"]'&&noProof.status===400&&formProof.status===400&&renewed.status===200,JSON.stringify([noProof.body,formProof.body,renewed.body]));

  // RFC 9207 2: "Authorization servers MAY additionally provide the issuer identifier to clients by any other mechanism."
  const challenge=await world.fetch(BANK+'/mcp',{method:'POST',from:LEGACY,json:{jsonrpc:'2.0',id:1,method:'ping'}});
  const resourceMetadata=(await world.fetch(BANK+'/.well-known/oauth-protected-resource/mcp',{from:LEGACY})).body;
  const identity=(await world.fetch(BANK+'/.well-known/openid-configuration',{from:LEGACY})).body;
  check('Beside the iss response parameter, the issuer identifier reaches clients through the resource\'s challenge and protected resource metadata and through the discovery documents',challenge.status===401&&/resource_metadata="https:\/\/bank\.lab\/\.well-known\/oauth-protected-resource\/mcp"/.test(challenge.headers['WWW-Authenticate'])&&JSON.stringify(resourceMetadata.authorization_servers)==='["'+BANK+'"]'&&identity.issuer===BANK&&metadata.issuer===BANK,JSON.stringify([challenge.headers,resourceMetadata]));
  // ---- JSONP revocation (RFC 7009 2.3) ----
  const jsonp=(origin,query)=>world.fetch(origin+'/revoke?'+new URLSearchParams(query),{method:'GET',from:'carol'});
  const missing=await jsonp(BANK,{client_id:clientId,callback:'ledger.onRevoked'});
  check('A JSONP revocation error calls the callback with the error object',missing.status===200&&/^application\/javascript/.test(missing.headers['Content-Type'])&&missing.body==='ledger.onRevoked({"error":"invalid_request"});',JSON.stringify(missing));
  const revoked=await jsonp(BANK,{token:renewed.body.refresh_token,token_type_hint:'refresh_token',client_id:clientId,callback:'ledger.onRevoked'});
  const afterRevocation=await world.fetch(BANK+'/token',{method:'POST',from:LEGACY,headers:{DPoP:proof(BANK)},form:{grant_type:'refresh_token',refresh_token:renewed.body.refresh_token,client_id:clientId}});
  check('A GET with a callback revokes the token and answers with a script that calls the callback with nothing',revoked.status===200&&revoked.body==='ledger.onRevoked();'&&afterRevocation.status===400,JSON.stringify([revoked,afterRevocation.body]));
  const injected=await jsonp(BANK,{token:'anything',client_id:clientId,callback:'alert(document.cookie)//'});
  check('A callback that is not the qualified name of a function is refused without a script',injected.status===400&&typeof injected.body==='object'&&injected.body.error==='invalid_request');
  const strictRegistered=await world.fetch(MCP+'/register',{method:'POST',from:LEGACY,json:{redirect_uris:[LEGACY+'/cb'],token_endpoint_auth_method:'none'}});
  const strictJSONP=await jsonp(MCP,{token:'anything',client_id:strictRegistered.body.client_id,callback:'ledger.onRevoked'});
  check('A strict profile offers no JSONP: a GET to its revocation endpoint is not allowed',strictJSONP.status===405&&(strictJSONP.headers.Allow||strictJSONP.headers.allow)==='POST');

  // ---- An OAuth client of two authorization servers (OAuth 2.1 7.13; RFC 9207) ----
  // ledger.lab signs people in at bank.lab or at mcp.lab, with one redirect URI;
  // one oauth-client actor per browser session, remembering the issuer it asked.
  const LEDGER='https://ledger.lab',configs={};
  for(const [as,issuer] of [['bank',BANK],['mcp',MCP]]){
    const r=await world.fetch(issuer+'/register',{method:'POST',from:LEDGER,json:{client_name:'Ledger',redirect_uris:[LEDGER+'/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code','refresh_token'],scope:'mcp:read'}});
    assert.equal(r.status,201,JSON.stringify(r.body));
    configs[as]={issuer,clientId:r.body.client_id,clientSecret:r.body.client_secret,redirectUri:LEDGER+'/callback',resource:issuer+'/mcp',scope:'mcp:read'};
  }
  const pending=new Map(),sessions=new Map();let counter=0;
  const processors=await LabProcessors.create({world,name:LEDGER,hooks:{onResponse:response=>{const done=pending.get(response.requestId);if(done){pending.delete(response.requestId);done(response)}}}});
  const host=new ActorHost({tinyactors,image,processors,system:'ledger-lab',datamodel:process.env.LAB_DATAMODEL||'native',observe:event=>world.trace({...event,party:LEDGER})});
  const answer=async(actor,event,data)=>{const requestId=LEDGER+'#'+(++counter);const reply=new Promise(resolve=>pending.set(requestId,resolve));await host.send(actor,event,{...data,requestId});await host.idle();return reply};
  const page=(response,cookie)=>({status:response.status,headers:{...response.headers,...(cookie?{'Set-Cookie':cookie}:{}),...(typeof response.body==='object'?{'Content-Type':'application/json'}:{})},body:typeof response.body==='object'?JSON.stringify(response.body):response.body});
  world.site(LEDGER,async request=>{
    const session=/(?:^|; )session=([^;]+)/.exec(request.headers.cookie||'')?.[1],actor=sessions.get(session);
    if(request.url.pathname==='/login'){const cfg={...configs[request.url.searchParams.get('as')],...(request.url.searchParams.get('mode')==='web_message'?{responseMode:'web_message'}:{})};const id=processors.random(),spawned=await host.spawn('oauth-client',{cfg});sessions.set(id,spawned);const returnTo=request.url.searchParams.get('returnTo');return page(await answer(spawned,'login',returnTo?{returnTo}:{}),'session='+id+'; HttpOnly; Secure; SameSite=Lax; Path=/')}
    if(actor===undefined)return{status:401,headers:{'Content-Type':'text/plain'},body:'Not signed in'};
    if(request.url.pathname==='/callback')return page(await answer(actor,'callback',{params:Object.fromEntries(request.url.searchParams)}));
    // The receiver page's script relays a message event (its origin and data, as the browser reports them) to the backend.
    if(request.url.pathname==='/message'&&request.method==='POST'){const message=JSON.parse(request.body);return page(await answer(actor,'message',{origin:message.origin,data:message.data}))}
    if(request.url.pathname==='/call')return page(await answer(actor,'call',{method:'tools/call',params:{name:'whoami'}}));
    return{status:404,headers:{},body:'Not found'};
  });
  // An authorization server whose access tokens are opaque handles: what the client
  // gets from bank.lab's token endpoint is replaced by a random handle, which the
  // resource resolves. A client that parsed its token would fail here.
  const handles=new Map();
  world.tamper(BANK,{
    request:request=>{const bearer=/^Bearer (.+)$/.exec(request.headers.authorization||'')?.[1];return handles.has(bearer)?{...request,headers:{...request.headers,authorization:'Bearer '+handles.get(bearer)}}:request},
    response:(request,response)=>{
      if(new URL(request.url).pathname!=='/token'||response.status!==200)return response;
      const body=JSON.parse(response.body),handle='h'+sha('handle-'+handles.size).slice(0,22);handles.set(handle,body.access_token);
      return{...response,body:JSON.stringify({...body,access_token:handle})};
    }});
  const alice=world.browser('alice');
  await alice.open(LEDGER+'/login?as=bank&returnTo=%2Freports%2Fq3');await alice.submit('Alice');await alice.submit('Allow');
  check('The client signs in at the first authorization server and records its issuer',alice.page.status===200&&alice.page.body.signedIn===true&&alice.page.body.issuer===BANK,JSON.stringify(alice.page.body));
  const ledgerAuthorize=new URL(world.events.filter(e=>e.kind==='response'&&e.location?.startsWith(BANK+'/authorize')).at(-1).location);
  check('The client customizes the request through state, not the redirect URI: the page to return to comes back in state and the person lands there',alice.page.body.returnTo==='/reports/q3'&&ledgerAuthorize.searchParams.get('redirect_uri')===LEDGER+'/callback'&&ledgerAuthorize.searchParams.get('state').endsWith('.'+encodeURIComponent('/reports/q3'))&&ledgerAuthorize.searchParams.get('state').length>45,ledgerAuthorize.href);
  await alice.open(LEDGER+'/call');
  const call=world.events.filter(e=>e.kind==='request'&&e.from===LEDGER&&e.to===BANK&&e.path.startsWith('/mcp')).at(-1);
  check('The client uses an access token whose value it cannot parse (an opaque handle) without trying to read it',alice.page.status===200&&/user_|alice/.test(JSON.stringify(alice.page.body))&&/^Bearer h[A-Za-z0-9_-]{22}$/.test(call?.headers?.authorization||''),JSON.stringify([alice.page.body,call?.headers]));
  check('A resource request carries the access token by one method only: the Authorization header, never the query or the body',!!call&&!/access_token/.test(call.path)&&!JSON.stringify(call.body||{}).includes('access_token')&&/^Bearer /.test(call.headers.authorization));
  // The same browser, a second session, at the other authorization server.
  await alice.open(LEDGER+'/login?as=mcp');
  const mcpState=new URL(world.events.filter(e=>e.kind==='response'&&e.location?.startsWith(MCP+'/authorize')).at(-1).location).searchParams.get('state');
  // An attacker relays a response of bank.lab into the session that asked mcp.lab.
  await alice.open(LEDGER+'/callback?'+new URLSearchParams({code:'code-from-bank',state:mcpState,iss:BANK}));
  check('A response of another authorization server is refused in the session that asked this one (mix-up defense with two servers)',alice.page.status===400&&/another issuer/.test(alice.page.body.error_description),JSON.stringify(alice.page.body));
  await alice.open(LEDGER+'/login?as=mcp');
  const secondState=new URL(world.events.filter(e=>e.kind==='response'&&e.location?.startsWith(MCP+'/authorize')).at(-1).location).searchParams.get('state');
  const mallory=world.browser('mallory');
  await mallory.open(LEDGER+'/callback?'+new URLSearchParams({code:'stolen',state:secondState,iss:MCP}));
  const malloryOwn=world.browser('mallory-session');await malloryOwn.open(LEDGER+'/login?as=mcp');
  await malloryOwn.open(LEDGER+'/callback?'+new URLSearchParams({code:'stolen',state:secondState,iss:MCP}));
  check('A response delivered to another browser than the one that sent the request is not processed',mallory.page.status===401&&malloryOwn.page.status===400&&malloryOwn.page.body.error==='unknown_state',JSON.stringify([mallory.page.status,malloryOwn.page.body]));

  // ---- Authorization responses by web message (RFC 9700 4.16) ----
  {
    const dave=world.browser('dave');
    await dave.open(LEDGER+'/login?as=bank&mode=web_message');await dave.submit('Alice');
    // Alice approved this client before (above): her consent may be reused, else she is asked.
    if(dave.forms().some(f=>f.buttons.some(b=>b.label==='Allow')))await dave.submit('Allow');
    const html=String(dave.page.body),targetOrigin=/data-target-origin="([^"]*)"/.exec(html)?.[1],message=JSON.parse(/<script type="application\/json" id="authorization-response"[^>]*>([^<]*)<\/script>/.exec(html)?.[1]||'null');
    const pageOrigin=new URL(dave.page.url).origin;
    check('The authorization server posts the response to the origin of the registered redirect URI only, never to "*"',targetOrigin===LEDGER&&!/postMessage\([^)]*['"]\*['"]/.test(html)&&!html.includes('"*"')&&message?.type==='authorization_response'&&typeof message.response.code==='string'&&message.response.iss===BANK&&pageOrigin===BANK,html.slice(0,300));
    const metadataModes=(await world.fetch(BANK+'/.well-known/oauth-authorization-server',{from:LEDGER})).body.response_modes_supported;
    const unregistered=await world.fetch(BANK+'/authorize?'+new URLSearchParams({response_type:'code',client_id:configs.bank.clientId,redirect_uri:'https://evil.lab/callback',scope:'mcp:read',state:'s',code_challenge:sha('x'),code_challenge_method:'S256',response_mode:'web_message'}),{from:'dave'});
    check('A redirect URI that does not match a registered one exactly gets no web message at all',unregistered.status===400&&!String(unregistered.body).includes('postMessage')&&metadataModes.includes('web_message'));
    // The browser delivers a message only to an opener whose origin is the target origin.
    const delivered=openerOrigin=>targetOrigin===openerOrigin;
    const relay=(origin,data)=>world.fetch(LEDGER+'/message',{method:'POST',from:'dave',cookie:dave.cookies(LEDGER),json:{origin,data}});
    const evil=await relay('https://evil.lab',message),lookalike=await relay('https://bank.lab.evil.lab',message),plain=await relay('http://bank.lab',message);
    check('Both ends are verified: the browser hands the message only to the registered origin, and the client takes messages only from the authorization server\'s origin, compared exactly',!delivered('https://evil.lab')&&delivered(LEDGER)&&[evil,lookalike,plain].every(r=>r.status===400&&r.body.error==='untrusted_message'),JSON.stringify([evil.body,lookalike.body,plain.body]));
    const wrongState=await relay(BANK,{...message,response:{...message.response,state:'forged-state'}});
    const wrongIssuer=await relay(BANK,{...message,response:{...message.response,iss:MCP}});
    check('A message from the right origin still passes every check of a redirect response: a state of another request is refused',wrongState.status===400&&wrongState.body.error==='unknown_state',JSON.stringify(wrongState.body));
    const accepted=wrongIssuer.status===400?null:wrongIssuer;
    check('A message naming another issuer is a mix-up and ends the attempt, as a redirect response would',wrongIssuer.status===400&&/another issuer/.test(wrongIssuer.body.error_description||''),JSON.stringify(wrongIssuer.body));
    // A fresh attempt, answered by the genuine message: the code is redeemed with PKCE.
    await dave.open(LEDGER+'/login?as=bank&mode=web_message');
    const fresh=String(dave.page.body).includes('authorization-response')?dave.page:(await dave.submit('Allow'),dave.page);
    const freshMessage=JSON.parse(/<script type="application\/json" id="authorization-response"[^>]*>([^<]*)<\/script>/.exec(String(fresh.body))?.[1]||'null');
    const signedIn=await relay(BANK,freshMessage);
    const exchange=world.events.filter(e=>e.kind==='request'&&e.from===LEDGER&&e.to===BANK&&e.path==='/token').at(-1);
    check('The genuine message from the authorization server signs the person in, the code redeemed with its PKCE verifier',signedIn.status===200&&signedIn.body.signedIn===true&&signedIn.body.issuer===BANK&&typeof exchange?.body?.code_verifier==='string',JSON.stringify([signedIn.body,fresh.status]));
    const strictURL=MCP+'/authorize?'+new URLSearchParams({response_type:'code',client_id:configs.mcp.clientId,redirect_uri:LEDGER+'/callback',scope:'mcp:read',state:'strict-state',code_challenge:sha('y'),code_challenge_method:'S256',response_mode:'web_message'});
    // The error goes back to the client after the person signed in (docs/PLAN.md decision 12).
    const strictBefore=await world.fetch(strictURL,{from:'erin'}),erin=world.browser('erin');
    await erin.open(strictURL);if(erin.forms().some(f=>f.buttons.some(b=>b.label==='Alice')))await erin.submit('Alice');
    const strictError=new URL(erin.page.url);
    const strictModes=(await world.fetch(MCP+'/.well-known/oauth-authorization-server',{from:LEDGER})).body.response_modes_supported;
    check('A strict profile offers no web messages: it does not list the mode and refuses a request for it',!strictModes.includes('web_message')&&!String(strictBefore.headers?.Location||'').startsWith(LEDGER)&&strictError.href.startsWith(LEDGER+'/callback?')&&strictError.searchParams.get('error')==='invalid_request'&&strictError.searchParams.get('state')==='strict-state'&&!String(erin.page.body).includes('postMessage'),JSON.stringify([strictModes,strictBefore.status,strictBefore.headers?.Location,erin.page.url]));
  }
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  const engine=process.env.LAB_ENGINE==='wasm'?'tinyactors-wasm':'tinyactors-embedded',esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  writeFileSync('evidence/tokens-lab'+(process.env.LAB_ENGINE==='wasm'?'-wasm':'')+'.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
  console.log('tokens lab: '+checks.length+' checks passed');
  await host.close();
}finally{await world.close()}
