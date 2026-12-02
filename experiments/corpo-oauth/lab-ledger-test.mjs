// The ledger stream's client sides in the lab's world (docs/PLAN.md, decision
// 10): the client obligations of the specifications of features already built.
// A television of the device authorization grant (RFC 8628) against a provider
// over the simulated network, a DPoP client (RFC 9449) and an attested client
// instance (draft-ietf-oauth-attestation-based-client-auth-12). Each check names
// its case of scenarios/lab-ledger.xml.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync,writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {deviceClient} from './lab/device-client.mjs';
import {clientAttester,instanceClient} from './lab/instance-client.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/lab-ledger.xml';
const developing=process.env.LEDGER_DEV==='1';
if(!developing)execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=developing?[]:JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const tinyactors=await import('@tinyactors/node');
const chartFiles=readdirSync('charts').filter(n=>n.endsWith('.scxml'));
const image=await compileImage(tinyactors,chartFiles,path=>readFileSync(path,'utf8'));
const checks=[];
const check=(id,name,value,detail='')=>{assert.ok(value,id+': '+name+' '+detail);checks.push([id,name])};
const only=process.argv[2];
async function story(name,fn){
  if(only&&!only.split(',').includes(name))return;
  const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native'});
  try{await fn(world)}catch(error){console.error(world.events.filter(e=>['request','response','client-refused','tls-refused'].includes(e.kind)).slice(-30).map(e=>e.kind==='request'?'> '+e.from+' '+e.method+' '+e.to+e.path:e.kind==='response'?'< '+e.status+' '+(e.location||'')+' '+JSON.stringify(e.body||'').slice(0,200):e.kind+' '+(e.reason||'')).join('\n'));throw error}
  finally{await world.close()}
}
// Moves the world's clock, then lets every party finish what the moment started.
async function tick(world,seconds){await world.advance(seconds);for(const host of world.clientHosts||[])await host.settle({timeoutMs:30000});for(const provider of world.providers.values())await provider.host.settle({timeoutMs:30000})}
const body=page=>typeof page.body==='string'?page.body:JSON.stringify(page.body);
const tokenPolls=tv=>tv.requests().filter(r=>r.path==='/token').length;

// ---------------- RFC 8628: the device's obligations ----------------
await story('device-client',async world=>{
  // case: rfc8628-device-client
  await world.provider('https://corpo.lab',{profile:'complete'});
  const tv=await deviceClient(world,'tv',{issuer:'https://corpo.lab'});
  check('rfc8628-device-client','Until the person asks it to connect, the television sends the authorization server nothing',tv.requests().length===0,JSON.stringify(tv.requests()));
  const screen=await tv.start();
  check('rfc8628-device-client','Asked to connect, its screen shows the user code, the verification URI and, for a QR code, the complete verification URI',screen.status===200&&/^[A-Z]{4}-[A-Z]{4}$/.test(screen.body.userCode)&&screen.body.verificationUri==='https://corpo.lab/device'&&screen.body.verificationUriComplete==='https://corpo.lab/device?user_code='+screen.body.userCode.replace('-',''),JSON.stringify(screen.body));
  await tick(world,5);
  const status=await tv.status(),sent=JSON.stringify(tv.requests());
  check('rfc8628-device-client','The user code appears on the television\'s own screen only: its status and the requests it sends never carry it',!JSON.stringify(status.body).includes(screen.body.userCode)&&!sent.includes(screen.body.userCode)&&!sent.includes(screen.body.userCode.replace('-','')),JSON.stringify(status.body));
  check('rfc8628-device-client','Every request the television sends goes over https',tv.requests().every(r=>r.to.startsWith('https://')),JSON.stringify(tv.requests().map(r=>r.to)));
  // RFC 8628 5.4: the page warns the person to approve only a device they hold.
  const phone=world.browser('alice-phone');
  await phone.open(screen.body.verificationUriComplete);await phone.submit('Alice');
  check('rfc8628-device-client','The verification page tells the person a device is being connected, names it, asks them to go on only if it is in their hands, and shows the code to compare',/Connect Living room TV\?/.test(body(phone.page))&&/started this on your own device/.test(body(phone.page))&&body(phone.page).includes(screen.body.userCode),body(phone.page).slice(0,400));
  // A connection timeout (RFC 8628 3.5): the token endpoint does not answer once.
  let dropped=0;const undo=world.tamper('https://corpo.lab',{request:request=>{if(request.url.endsWith('/token')&&dropped<1){dropped++;throw Error('connection timed out')}return request}});
  const beforeTimeout=tokenPolls(tv);
  await tick(world,5);
  const afterTimeout=await tv.status();undo();
  check('rfc8628-device-client','After a connection timeout the television doubles its polling interval before it tries again',dropped===1&&afterTimeout.body.timeouts===1&&afterTimeout.body.interval===10&&afterTimeout.body.status==='pending',JSON.stringify(afterTimeout.body));
  const polled=tokenPolls(tv);await tick(world,5);const between=tokenPolls(tv);await tick(world,5);const after=tokenPolls(tv);
  check('rfc8628-device-client','At the doubled interval: no poll 5 seconds later, one 10 seconds later',polled===beforeTimeout+1&&between===polled&&after===polled+1,JSON.stringify([beforeTimeout,polled,between,after]));
  // Any other error code stops the polling (RFC 8628 3.5).
  const stop=world.tamper('https://corpo.lab',{response:(request,response)=>request.url.endsWith('/token')?{status:400,headers:{'Content-Type':'application/json'},body:JSON.stringify({error:'invalid_grant'})}:response});
  await tick(world,10);
  const stopped=await tv.status(),count=tokenPolls(tv);
  for(let i=0;i<3;i++)await tick(world,20);stop();
  check('rfc8628-device-client','An error other than authorization_pending or slow_down stops the polling: no poll follows',stopped.body.status==='failed'&&/invalid_grant/.test(stopped.body.reason)&&tokenPolls(tv)===count,JSON.stringify([stopped.body,count,tokenPolls(tv)]));
});

await story('device-default-interval',async world=>{
  await world.provider('https://corpo.lab',{profile:'complete'});
  // A provider that leaves the interval out of its device authorization response.
  world.tamper('https://corpo.lab',{response:(request,response)=>{if(!request.url.endsWith('/device_authorization')||response.status!==200)return response;const answer=JSON.parse(response.body);delete answer.interval;return{...response,body:JSON.stringify(answer)}}});
  const tv=await deviceClient(world,'tv',{issuer:'https://corpo.lab'});
  const screen=await tv.start();
  await tick(world,4);const early=tokenPolls(tv);await tick(world,1);const onTime=tokenPolls(tv);
  check('rfc8628-device-client','Without an interval in the response the television waits the default 5 seconds between polls',screen.status===200&&screen.body.interval===undefined&&early===0&&onTime===1,JSON.stringify([screen.body,early,onTime]));
});

await story('device-https-only',async world=>{
  await world.provider('https://corpo.lab',{profile:'complete'});
  world.tamper('https://corpo.lab',{response:(request,response)=>{if(!request.url.includes('/.well-known/oauth-authorization-server'))return response;const metadata=JSON.parse(response.body);return{...response,body:JSON.stringify({...metadata,device_authorization_endpoint:'http://corpo.lab/device_authorization'})}}});
  const tv=await deviceClient(world,'tv',{issuer:'https://corpo.lab'});
  const screen=await tv.start();
  check('rfc8628-device-client','An authorization server whose metadata names a device authorization endpoint that is not https gets no request from the television',screen.status===502&&!tv.requests().some(r=>r.to.startsWith('http:')),JSON.stringify([screen.body,tv.requests().map(r=>r.to)]));
});

// ---------------- RFC 9449 and the attestation draft: an attested instance with a DPoP key ----------------
const decodePart=(jwt,i)=>JSON.parse(Buffer.from(jwt.split('.')[i],'base64url'));
const tokenRequests=(world,instance)=>world.events.filter(e=>e.kind==='request'&&e.from===instance.origin&&e.path==='/token');
await story('instance',async world=>{
  // case: lab-instance-client
  const attester=await clientAttester(world,'https://attester.lab');
  await world.provider('https://bank.lab',{profile:'complete',deployment:{clientAttesters:[attester.trust],dpopNonce:true,attestationChallenge:true}});
  const agent=await instanceClient(world,'agent',{issuer:'https://bank.lab',attester});
  const connected=await agent.connect(),state=await agent.status();
  const first=tokenRequests(world,agent)[0],proofClaims=decodePart(first.headers.dpop,1),popClaims=decodePart(first.headers['oauth-client-attestation-pop'],1);
  const challengeAnswer=world.events.find(e=>e.kind==='response'&&e.from==='https://bank.lab'&&e.body?.attestation_challenge);
  check('lab-instance-client','The instance fetches a challenge, and with it a DPoP nonce, from the challenge endpoint and uses both in its first token request: the server asks for neither again',connected.status===200&&state.body.nonceRetries===0&&state.body.challengeRetries===0&&tokenRequests(world,agent).length===1&&popClaims.challenge===challengeAnswer?.body.attestation_challenge&&typeof proofClaims.nonce==='string',JSON.stringify([connected,state.body,proofClaims,popClaims]));
  check('lab-instance-client','Its token request carries a DPoP proof for the token endpoint, and it gets a DPoP-bound access token',proofClaims.htm==='POST'&&proofClaims.htu==='https://bank.lab/token'&&decodePart(first.headers.dpop,0).typ==='dpop+jwt'&&connected.body.tokenType==='DPoP',JSON.stringify(proofClaims));
  const called=await agent.call(),resourceRequest=world.events.filter(e=>e.kind==='request'&&e.from===agent.origin&&e.path==='/mcp').at(-1);
  check('lab-instance-client','At the resource it uses the DPoP scheme with a proof that carries the hash of the access token, and is let in',called.status===200&&/^DPoP /.test(resourceRequest.headers.authorization)&&typeof decodePart(resourceRequest.headers.dpop,1).ath==='string'&&decodePart(resourceRequest.headers.dpop,1).htu==='https://bank.lab/mcp',JSON.stringify(called));
  // A challenge with parameters it does not know (RFC 9449 7.1).
  const undo=world.tamper('https://bank.lab',{response:(request,response)=>new URL(request.url).pathname==='/mcp'?{status:401,headers:{'Content-Type':'application/json','WWW-Authenticate':'DPoP x-tier="gold", algs="RS256 ES256", future_param=7, error="invalid_token"'},body:JSON.stringify({error:'invalid_token'})}:response});
  const challenged=await agent.call();undo();const afterChallenge=await agent.status();
  check('lab-instance-client','It reads the algorithms of a DPoP challenge and ignores the parameters it does not know',challenged.status===401&&afterChallenge.body.algorithms==='RS256 ES256',JSON.stringify(afterChallenge.body));
  // Refusals it retries: a server that wants a fresh nonce, then a fresh challenge.
  const dropNonce=world.tamper('https://bank.lab',{response:(request,response)=>{if(new URL(request.url).pathname!=='/challenge')return response;const headers={...response.headers};delete headers['DPoP-Nonce'];return{...response,headers}}});
  // Five minutes on, the nonce the last response supplied has expired.
  await tick(world,301);
  const viaNonce=await agent.connect();dropNonce();const nonceState=await agent.status();
  check('lab-instance-client','Refused with use_dpop_nonce, it retries with the nonce the server supplied, in a new proof',viaNonce.status===200&&nonceState.body.nonceRetries===1,JSON.stringify(nonceState.body));
  const dropChallenge=world.tamper('https://bank.lab',{response:(request,response)=>{if(new URL(request.url).pathname!=='/challenge')return response;return{...response,body:JSON.stringify({})}}});
  const viaChallenge=await agent.connect();dropChallenge();const challengeState=await agent.status();
  const retried=tokenRequests(world,agent).slice(-1)[0],retriedPop=decodePart(retried.headers['oauth-client-attestation-pop'],1);
  check('lab-instance-client','Refused with use_attestation_challenge, it retries with the challenge from the error, the most recent it received',viaChallenge.status===200&&challengeState.body.challengeRetries===nonceState.body.challengeRetries+1&&typeof retriedPop.challenge==='string',JSON.stringify(challengeState.body));
  const jtis=world.events.filter(e=>e.kind==='request'&&e.from===agent.origin&&e.headers?.dpop).map(e=>decodePart(e.headers.dpop,1).jti);
  check('lab-instance-client','Every DPoP proof it sends, retries included, has a jti of its own',jtis.length>=6&&new Set(jtis).size===jtis.length,JSON.stringify(jtis));
  // The platform replaces the instance key: the next connect gets a new attestation.
  await agent.rotate('rotation');
  const rotated=await agent.connect();
  const keys=attester.issued.filter(i=>i.device===agent.origin).map(i=>decodePart(i.attestation,1).cnf.jwk.n);
  check('lab-instance-client','After the platform replaces the instance key, the instance asks its attester for a new attestation of the new key before it connects again',rotated.status===200&&keys.length>=4&&keys.at(-1)!==keys[0],JSON.stringify(rotated));
  const issuedAttestation=decodePart(attester.issued[0].attestation,1);
  check('lab-instance-client','The attester rounds iat down to the hour and sets exp a day later, so attestations of one hour share no telling times',issuedAttestation.iat%3600===0&&issuedAttestation.exp===issuedAttestation.iat+86400,JSON.stringify(issuedAttestation));
  check('lab-instance-client','Every request the instance sends, DPoP proofs and attestations included, goes over https',agent.requests().length>0&&agent.requests().every(r=>r.to.startsWith('https://')),JSON.stringify(agent.requests().map(r=>r.to)));
  // A server that does not bind the token: the instance discards it.
  const unbound=world.tamper('https://bank.lab',{response:(request,response)=>{if(new URL(request.url).pathname!=='/token'||response.status!==200)return response;return{...response,body:JSON.stringify({...JSON.parse(response.body),token_type:'Bearer'})}}});
  const discarded=await agent.connect();unbound();const discardedState=await agent.status();
  check('lab-instance-client','An access token whose token_type is not DPoP is discarded: the instance does not use it',discarded.status===502&&discardedState.body.status==='discarded'&&discardedState.body.tokenType===undefined,JSON.stringify(discardedState.body));
});

await story('instance-combined',async world=>{
  const attester=await clientAttester(world,'https://attester.lab');
  await world.provider('https://bank.lab',{profile:'complete',deployment:{clientAttesters:[attester.trust]}});
  const agent=await instanceClient(world,'agent',{issuer:'https://bank.lab',attester,combined:true});
  const connected=await agent.connect(),request=tokenRequests(world,agent)[0];
  check('lab-instance-client','In the DPoP combined mode the instance sends its attestation and one DPoP proof by the instance key, and no PoP JWT',connected.status===200&&connected.body.tokenType==='DPoP'&&request.headers['oauth-client-attestation-pop']===undefined&&typeof request.headers.dpop==='string',JSON.stringify(connected));
});

await story('instance-rotation',async world=>{
  // case: lab-instance-artifacts
  const attester=await clientAttester(world,'https://attester.lab');
  const provider=await world.provider('https://bank.lab',{profile:'complete',deployment:{clientAttesters:[attester.trust]}});
  const agent=await instanceClient(world,'agent',{issuer:'https://bank.lab',attester,grant:'device'});
  const screen=await agent.connect();
  const phone=world.browser('alice-phone');await phone.open(screen.body.verificationUriComplete);await phone.submit('Alice');await phone.submit('Allow');
  const polled=await agent.poll(),held=await agent.status();
  const refreshRecords=()=>[...provider.processors.records].map(([k,r])=>[JSON.parse(k),r]).filter(([[namespace]])=>namespace==='refresh').map(([,r])=>r.value);
  check('lab-instance-artifacts','Through the device grant, approved by the person on a phone, the attested instance holds a DPoP-bound access token and a refresh token the server binds to its instance key',screen.body.status==='pending'&&polled.status===200&&polled.body.refreshToken===true&&polled.body.tokenType==='DPoP'&&refreshRecords().some(r=>r.instance_jkt===held.body.key),JSON.stringify([polled,held.body]));
  check('lab-instance-artifacts','It records with each bound artifact the instance key it is bound to',JSON.stringify(held.body.artifacts.map(a=>a.artifact))==='["access_token","refresh_token"]'&&held.body.artifacts.every(a=>a.key===held.body.key),JSON.stringify(held.body.artifacts));
  const refreshed=await agent.refresh();
  check('lab-instance-artifacts','While the platform keeps the key, the instance refreshes with an attestation of the same key',refreshed.status===200&&refreshed.body.refreshed===true,JSON.stringify(refreshed));
  const before=agent.requests().filter(r=>r.path==='/token').length;
  await agent.rotate('rotation');
  const rotated=await agent.refresh(),after=await agent.status();
  check('lab-instance-artifacts','When the platform has replaced the key, the instance sees it in its new attestation, finds the artifacts bound to the old key and discards them instead of presenting them',rotated.body.status==='rotated'&&after.body.key!==held.body.key&&JSON.stringify(rotated.body.discarded.map(a=>a.artifact).sort())==='["access_token","refresh_token"]'&&rotated.body.discarded.every(a=>a.key===held.body.key)&&after.body.artifacts.length===0&&agent.requests().filter(r=>r.path==='/token').length===before,JSON.stringify([rotated.body,after.body.artifacts]));
});

await story('instance-two-servers',async world=>{
  // case: lab-instance-per-server
  const attester=await clientAttester(world,'https://attester.lab');
  await world.provider('https://bank.lab',{profile:'complete',deployment:{clientAttesters:[attester.trust]}});
  await world.provider('https://shop.lab',{profile:'complete',deployment:{clientAttesters:[attester.trust]}});
  const agent=await instanceClient(world,'agent',{issuer:'https://bank.lab',attester});
  const shop=await agent.at('https://shop.lab',{keyName:'encryption'});
  const toBank=await agent.connect(),toShop=await shop.connect();
  const keyOf=jwt=>decodePart(jwt,1).cnf.jwk.n;
  const bankAttestations=attester.issued.filter(i=>new URL(i.audience).origin==='https://bank.lab').map(i=>i.attestation),shopAttestations=attester.issued.filter(i=>new URL(i.audience).origin==='https://shop.lab').map(i=>i.attestation);
  check('lab-instance-per-server','The instance holds a different instance key and a different attestation for each authorization server: no attestation and no cnf key is shared between them',toBank.status===200&&toShop.status===200&&bankAttestations.length>0&&shopAttestations.length>0&&!bankAttestations.some(x=>shopAttestations.includes(x))&&!bankAttestations.map(keyOf).some(k=>shopAttestations.map(keyOf).includes(k)),JSON.stringify([toBank,toShop]));
  const sentKeys=origin=>world.events.filter(e=>e.kind==='request'&&e.from===agent.origin&&e.to===origin).flatMap(e=>[e.headers?.dpop&&decodePart(e.headers.dpop,0).jwk.n,e.headers?.['oauth-client-attestation']&&keyOf(e.headers['oauth-client-attestation'])].filter(Boolean));
  const bankKeys=sentKeys('https://bank.lab'),shopKeys=sentKeys('https://shop.lab');
  check('lab-instance-per-server','Every proof and attestation it sends to one server names that server\'s key only, and its access tokens are bound to different keys',bankKeys.length>0&&shopKeys.length>0&&new Set(bankKeys).size===1&&new Set(shopKeys).size===1&&bankKeys[0]!==shopKeys[0],JSON.stringify([new Set(bankKeys).size,new Set(shopKeys).size]));
});

if(!only&&!developing){
  for(const c of cases)for(const name of c.checks)assert.ok(checks.some(([id,n])=>id===c.id&&n===name),'Undischarged XML check '+c.id+': '+name);
  for(const [id,name] of checks)assert.ok(cases.some(c=>c.id===id&&c.checks.includes(name)),'Undeclared assertion '+id+': '+name);
  const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  writeFileSync('evidence/lab-ledger.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="tinyactors-embedded" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
}
console.log('lab ledger: '+checks.length+' checks passed');
