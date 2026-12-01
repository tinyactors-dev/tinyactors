// An OpenID relying party in the lab's world: issuer discovery and provider
// configuration (charts/rp-discovery.scxml), then the Implicit Flow and UserInfo
// (charts/oidc-rp.scxml) against a provider of the complete profile, with the
// responses an attacker or a broken provider would send instead. Each check
// names its case of scenarios/lab-relying-party.xml.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync,writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {relyingParty,webfinger} from './lab/agents.mjs';
import {importKeyPair,signJWT,parts} from './lab/crypto.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/lab-relying-party.xml';
const developing=process.env.CLIENTS_DEV==='1';
if(!developing)execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=developing?[]:JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const wasm=process.env.LAB_ENGINE==='wasm';
const tinyactors=await import(wasm?'@tinyactors/wasm':'@tinyactors/node');
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
// The lab's providers sign with the unsafe fixture key: a test can forge what an attacker would.
const fixture=await importKeyPair(unsafeFixtureKeys.corpo);
const forge=(claims,header={alg:'RS256',typ:'JWT',kid:'corpo-1'})=>signJWT(fixture.privateKey,header,claims);
const checks=[];
const check=(id,name,value,detail='')=>{assert.ok(value,id+': '+name+' '+detail);checks.push([id,name])};
const only=process.argv[2];
async function story(name,fn){
  if(only&&!only.split(',').includes(name))return;
  const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native'});
  if(process.env.CLIENTS_TRACE)world.subscribe(e=>{if(e.kind==='request')process.stderr.write('> '+e.from+' '+e.method+' '+e.to+e.path.slice(0,90)+'\n')});
  try{await world.provider('https://op.lab',{profile:'complete'});await fn(world)}
  catch(error){console.error(world.events.filter(e=>['request','response','client-refused','tls-refused'].includes(e.kind)).slice(-30).map(e=>e.kind==='request'?'> '+e.from+' '+e.method+' '+e.to+e.path.slice(0,120):e.kind==='response'?'< '+e.status+' '+(e.location||'').slice(0,120)+' '+JSON.stringify(e.body||'').slice(0,160):e.kind+' '+e.reason).join('\n'));throw error}
  finally{await world.close()}
}
const requests=(world,test=()=>true)=>world.events.filter(e=>e.kind==='request'&&test(e));
const json=page=>{try{return typeof page.body==='string'?JSON.parse(page.body):page.body}catch{return page.body}};
const text=page=>typeof page.body==='string'?page.body:JSON.stringify(page.body);
// Signs in at the provider: the person presses what the pages offer.
async function through(browser){
  for(let i=0;i<4;i++){
    if(/login\.lab\/sign-in/.test(browser.page.url))await browser.submit('Alice');
    else if(browser.forms().some(f=>f.buttons.some(b=>b.label==='Allow')))await browser.submit('Allow');
    else break;
  }
  return browser.page;
}
// Rewrites the authorization response the provider sends to the relying party.
const rewrite=(world,fn)=>world.tamper('https://op.lab',{response:async(request,response)=>{const location=response.headers?.Location;if(location?.startsWith('https://rp.lab/callback')){const url=new URL(location);const fields=new URLSearchParams(url.hash.slice(1));await fn(fields,url);url.hash=fields.toString();response.headers.Location=url.href}return response}});
const reissue=async(fields,change)=>{const {claims}=parts(fields.get('id_token'));fields.set('id_token',await forge({...claims,...change}))};

await story('discovery',async world=>{
  const asked=webfinger(world,'https://people.lab',()=>'https://op.lab');
  await relyingParty(world,'https://known.lab',{issuer:'https://op.lab'});
  const known=world.browser('known');await known.open('https://known.lab/');
  check('rp-issuer-known','A relying party that knows the issuer out of band skips issuer discovery and goes to the provider\'s configuration',new URL(known.page.url).origin==='https://login.lab'&&asked.length===0&&requests(world,e=>e.from==='https://known.lab'&&e.path==='/.well-known/openid-configuration').length===1);
  await relyingParty(world,'https://rp.lab');
  const alice=world.browser('alice');
  await alice.open('https://rp.lab/');
  const form=alice.forms()[0];
  check('rp-identifier-csrf','The identifier form carries a token against cross-site request forgery',form.method==='POST'&&form.fields.csrf?.length>20);
  const forged=await world.fetch('https://rp.lab/discover',{method:'POST',from:'https://evil.lab',cookie:alice.cookies('https://rp.lab'),form:{identifier:'alice@people.lab',csrf:'forged'}});
  check('rp-identifier-csrf','A submission without that token (a forged cross-site request) is refused, and discovery does not start',forged.status===403&&asked.length===0,JSON.stringify(forged.body));
  const attempt=async identifier=>{await alice.open('https://rp.lab/');const before=asked.length;await alice.submit('Sign in',{identifier});return{page:alice.page,asked:asked.slice(before)}};
  let result=await attempt('alice@people.lab');
  const query=new URLSearchParams(requests(world,e=>e.to==='https://people.lab').at(-1).path.split('?')[1]);
  check('rp-webfinger','The relying party asks the host\'s WebFinger endpoint with the resource and the issuer link relation as rel',query.get('resource')==='acct:alice@people.lab'&&query.get('rel')==='http://openid.net/specs/connect/1.0/issuer'&&requests(world,e=>e.to==='https://people.lab').at(-1).method==='GET');
  check('rp-identifier-normalization','An e-mail-like identifier is an acct URI at its host',result.asked[0]?.resource==='acct:alice@people.lab');
  check('rp-webfinger','The issuer WebFinger names is the provider the person is sent to',new URL(result.page.url).origin==='https://login.lab');
  await through(alice);
  check('rp-webfinger','The sign-in completes with the discovered provider',alice.page.status===200&&json(alice.page).view==='signed-in',text(alice.page));
  result=await attempt('https://people.lab/alice#work');
  check('rp-identifier-normalization','A URL identifier keeps its path and loses its fragment',result.asked[0]?.resource==='https://people.lab/alice');
  result=await attempt('people.lab/alice');
  check('rp-identifier-normalization','An identifier without a scheme is an https URL',result.asked[0]?.resource==='https://people.lab/alice');
  result=await attempt('acct:alice@people.lab');
  check('rp-identifier-normalization','An identifier with a scheme and a rootless path is used as that URI',result.asked[0]?.resource==='acct:alice@people.lab');
  result=await attempt('alice@example.lab@people.lab');
  check('rp-identifier-normalization','An account whose local name is itself an e-mail address: the inner @ is percent-encoded, the host is the last part',result.asked[0]?.resource==='acct:alice%40example.lab@people.lab');
  for(const [identifier,why] of [['"alice"@people.lab','a quoted local part'],['Alice <alice@people.lab>','a display name'],['alice(work)@people.lab','a comment']]){
    result=await attempt(identifier);
    check('rp-identifier-normalization','RFC 5322\'s extras are not part of an account identifier: '+why+' is refused',result.page.status===400&&result.asked.length===0,text(result.page));
  }
  result=await attempt('/alice');
  check('rp-identifier-authority','An identifier without an authority component is refused',result.page.status===400&&/authority/.test(json(result.page).error_description)&&result.asked.length===0);
  result=await attempt('acct:alice');
  check('rp-identifier-authority','An acct identifier without a host is refused',result.page.status===400&&result.asked.length===0);
  result=await attempt('=alice*example');
  check('rp-identifier-types','An XRI, an identifier type no extension of this relying party supports, is refused',result.page.status===400&&/XRI/.test(json(result.page).error_description)&&result.asked.length===0);
});

await story('impersonation',async world=>{
  // An attacker publishes a configuration claiming the real provider's issuer.
  world.site('https://evil.lab',request=>request.url.pathname==='/.well-known/openid-configuration'?{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({issuer:'https://op.lab',authorization_endpoint:'https://evil.lab/authorize',token_endpoint:'https://evil.lab/token',jwks_uri:'https://evil.lab/jwks',registration_endpoint:'https://evil.lab/register'})}:{status:404,headers:{},body:''});
  webfinger(world,'https://people.lab',resource=>resource.includes('mallory')?'https://evil.lab':'https://op.lab');
  await relyingParty(world,'https://rp.lab');
  const alice=world.browser('alice');
  await alice.open('https://rp.lab/');await alice.submit('Sign in',{identifier:'mallory@people.lab'});
  check('rp-configuration-issuer','A configuration whose issuer is not exactly the issuer it was fetched for is not used',alice.page.status===400&&/another issuer/.test(json(alice.page).error_description)&&!requests(world,e=>e.to==='https://evil.lab'&&e.path==='/register').length,text(alice.page));
  // The ID token must name the same issuer.
  const undo=rewrite(world,fields=>reissue(fields,{iss:'https://op.lab.evil.lab'}));
  await alice.open('https://rp.lab/');await alice.submit('Sign in',{identifier:'alice@people.lab'});await through(alice);
  check('rp-configuration-issuer','An ID token whose iss is not the discovered issuer is refused, though its signature verifies',alice.page.status===401&&/ID token is not valid/.test(json(alice.page).error),text(alice.page));
  undo();
  // TLS: a DNS hijacker of the provider cannot answer the configuration request.
  const seen=[];world.hijack('https://op.lab',request=>{seen.push(request);return{status:200,headers:{'Content-Type':'application/json'},body:'{}'}});
  await relyingParty(world,'https://known.lab',{issuer:'https://op.lab'});
  const bob=world.browser('bob');await bob.open('https://known.lab/');
  check('rp-configuration-tls','The configuration request checks the provider\'s certificate: a hijacked name gets no request',bob.page.status===400&&/TLS/.test(json(bob.page).error_description)&&seen.length===0,text(bob.page));
});

await story('implicit',async world=>{
  webfinger(world,'https://people.lab',()=>'https://op.lab');
  const rp=await relyingParty(world,'https://rp.lab');
  const alice=world.browser('alice');
  const signIn=async()=>{await alice.open('https://rp.lab/');await alice.submit('Sign in',{identifier:'alice@people.lab'});return through(alice)};
  await signIn();
  const request=new URLSearchParams(requests(world,e=>e.to==='https://op.lab'&&e.path.startsWith('/authorize')).at(-1).path.split('?')[1]);
  const effects=rp.processors.effects;
  check('rp-implicit','An Implicit Flow request: response_type id_token token, with a nonce',request.get('response_type')==='id_token token'&&request.get('nonce')?.length>20);
  check('rp-implicit','The response comes in the fragment and the relying party signs the person in',alice.page.status===200&&json(alice.page).view==='signed-in'&&new URL(alice.page.url).hash.includes('id_token='),text(alice.page));
  check('rp-implicit','The ID token\'s signature is verified with the provider\'s keys, by the algorithm of its header',effects.some(e=>e.event==='verify'&&e.data.keyRef==='google')&&requests(world,e=>e.from==='https://rp.lab'&&e.path==='/jwks').length===1);
  check('rp-implicit','The access token is checked against the ID token\'s at_hash',effects.some(e=>e.event==='oidc-hash'));
  const callback=alice.page.url;
  await alice.open(callback);
  check('rp-implicit-replay','The same response replayed to the session is refused',alice.page.status===400,text(alice.page));
  const fail=async change=>{const undo=rewrite(world,change);await signIn();undo();return alice.page};
  let page=await fail(fields=>{fields.delete('token_type')});
  check('rp-implicit-conformance','A response without token_type does not conform to the response type and is refused',page.status===401&&/does not conform/.test(json(page).error),text(page));
  page=await fail(fields=>{fields.delete('access_token')});
  check('rp-implicit-conformance','A response without the access token its response type asks for is refused',page.status===401&&/does not conform/.test(json(page).error),text(page));
  page=await fail((fields,url)=>{for(const [k,v] of fields)url.searchParams.set(k,v);[...fields.keys()].forEach(k=>fields.delete(k))});
  check('rp-implicit-oauth','An Implicit Flow response in the query, not the fragment, is refused',page.status===401&&/does not conform|fragment/.test(json(page).error),text(page));
  page=await fail(fields=>{fields.set('state','another-state-value-entirely-0000000000')});
  check('rp-implicit-oauth','A response for another state is not this session\'s (RFC 6749 10.12)',page.status===400&&json(page).error==='unknown_state',text(page));
  page=await fail(fields=>{const jwt=fields.get('id_token');fields.set('id_token',jwt.slice(0,-6)+(jwt.slice(-6)==='AAAAAA'?'BBBBBB':'AAAAAA'))});
  check('rp-implicit-id-token','An ID token whose signature does not verify is refused',page.status===401&&/signature/.test(json(page).error),text(page));
  page=await fail(async fields=>{const {claims}=parts(fields.get('id_token'));const unsigned=(await forge(claims,{alg:'none',typ:'JWT'})).split('.').slice(0,2).join('.')+'.';fields.set('id_token',unsigned)});
  check('rp-implicit-id-token','An unsigned ID token (alg none) is refused',page.status===401,text(page));
  page=await fail(fields=>reissue(fields,{nonce:'a-nonce-this-request-never-sent'}));
  check('rp-implicit-nonce','An ID token whose nonce is not the one the request sent is refused',page.status===401&&/nonce/.test(json(page).error),text(page));
  page=await fail(fields=>reissue(fields,{at_hash:'AAAAAAAAAAAAAAAAAAAAAA'}));
  check('rp-implicit-at-hash','An access token that does not match the ID token\'s at_hash is refused',page.status===401&&/at_hash|access token/i.test(json(page).error),text(page));
  page=await fail(fields=>reissue(fields,{aud:'another-client'}));
  check('rp-implicit-id-token','An ID token for another client is refused, as in the code flow',page.status===401,text(page));
  page=await fail(fields=>reissue(fields,{exp:world.now()-1}));
  check('rp-implicit-id-token','An expired ID token is refused, as in the code flow',page.status===401,text(page));
  // response_type id_token: no access token, so no access token validation and no UserInfo.
  const only=await relyingParty(world,'https://idonly.lab',{responseType:'id_token'});
  const bob=world.browser('bob');await bob.open('https://idonly.lab/');await bob.submit('Sign in',{identifier:'alice@people.lab'});await through(bob);
  check('rp-implicit-id-token-only','With response_type id_token there is no access token to validate: the ID token alone signs the person in',bob.page.status===200&&json(bob.page).view==='signed-in'&&!only.processors.effects.some(e=>e.event==='oidc-hash')&&!requests(world,e=>e.from==='https://idonly.lab'&&e.path==='/userinfo').length,text(bob.page));
});

await story('userinfo',async world=>{
  webfinger(world,'https://people.lab',()=>'https://op.lab');
  await relyingParty(world,'https://rp.lab');
  const alice=world.browser('alice');
  await alice.open('https://rp.lab/');await alice.submit('Sign in',{identifier:'alice@people.lab'});await through(alice);
  const call=requests(world,e=>e.from==='https://rp.lab'&&e.path==='/userinfo').at(-1);
  check('rp-userinfo-request','The UserInfo request is a GET with the access token as a Bearer token in the Authorization header',call.method==='GET'&&/^Bearer ey/.test(call.headers.authorization)&&!/access_token/.test(call.path)&&alice.page.status===200,JSON.stringify(call));
  const undo=world.tamper('https://op.lab',{response:(request,response)=>{if(new URL(request.url).pathname==='/userinfo'&&response.status===200){const body=JSON.parse(response.body);body.sub='someone-else';response.body=JSON.stringify(body)}return response}});
  await alice.open('https://rp.lab/');await alice.submit('Sign in',{identifier:'alice@people.lab'});await through(alice);
  check('rp-userinfo-sub','A UserInfo response whose sub is not the ID token\'s is not used',alice.page.status===401&&/UserInfo/.test(json(alice.page).error),text(alice.page));
  undo();
  const signed=await relyingParty(world,'https://signed.lab',{registration:{userinfo_signed_response_alg:'RS256'}});
  const bob=world.browser('bob');
  await bob.open('https://signed.lab/');await bob.submit('Sign in',{identifier:'alice@people.lab'});await through(bob);
  const answered=world.events.filter(e=>e.kind==='response'&&e.from==='https://op.lab'&&e.to==='https://signed.lab').at(-1);
  check('rp-userinfo-signed','A signed UserInfo response is validated (its signature with the provider\'s keys, its issuer and audience) before it is used',bob.page.status===200&&json(bob.page).view==='signed-in'&&signed.processors.effects.filter(e=>e.event==='verify').length===2&&answered.body===undefined,text(bob.page));
  world.tamper('https://op.lab',{response:(request,response)=>{if(new URL(request.url).pathname==='/userinfo'&&response.status===200)response.body=response.body.slice(0,-4)+(response.body.endsWith('AAAA')?'BBBB':'AAAA');return response}});
  await bob.open('https://signed.lab/');await bob.submit('Sign in',{identifier:'alice@people.lab'});await through(bob);
  check('rp-userinfo-signed','A signed UserInfo response whose signature does not verify is not used',bob.page.status===401&&/signed UserInfo/.test(json(bob.page).error),text(bob.page));
});

if(!only&&!developing){
  for(const c of cases)for(const name of c.checks)assert.ok(checks.some(([id,n])=>id===c.id&&n===name),'Undischarged XML check '+c.id+': '+name);
  for(const [id,name] of checks)assert.ok(cases.some(c=>c.id===id&&c.checks.includes(name)),'Undeclared assertion '+id+': '+name);
  const engine=wasm?'tinyactors-wasm':'tinyactors-embedded',esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  writeFileSync('evidence/lab-relying-party'+(wasm?'-wasm':'')+'.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
}
console.log('lab relying party: '+checks.length+' checks passed');
if(process.env.PRINT_CHECKS)console.log(JSON.stringify(checks));
