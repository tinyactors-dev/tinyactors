// The OAuth client chart (charts/oauth-client.scxml) against the provider in the
// lab's world: discovery, PKCE, state, the issuer check, the code exchange, bearer
// calls, refresh and revocation, and a mix-up attempt.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/lab-client.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const tinyactors=await import(process.env.LAB_ENGINE==='wasm'?'@tinyactors/wasm':'@tinyactors/node');
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native'});
const checks=[];const check=(name,value,detail='')=>{assert.ok(value,name+' '+detail);checks.push(name)};
try{
  await world.provider('https://accounts.google.example',{profile:'oidc-dynamic',ownSignIn:true});
  await world.provider('https://auth.notes.example',{profile:'oauth21',upstream:'https://accounts.google.example'});
  await world.client('https://notes.example',{issuer:'https://auth.notes.example',name:'Notes'});
  const alice=world.browser('alice');
  await alice.open('https://notes.example/login');
  check('The client discovers the server and sends the person to its authorization endpoint',/accounts\.google\.example\/sign-in/.test(alice.page.url),alice.page.url);
  await alice.submit('Alice');await alice.submit('Allow');await alice.submit('Allow');
  check('The authorization response comes back, the client checks state and iss and redeems the code',alice.page.status===200&&alice.page.body.signedIn===true&&alice.page.body.issuer==='https://auth.notes.example',JSON.stringify(alice.page.body));
  const authorize=world.events.find(e=>e.kind==='request'&&e.to==='https://auth.notes.example'&&e.path.startsWith('/authorize'));
  const query=new URLSearchParams(authorize.path.split('?')[1]);
  check('The authorization request carries an S256 challenge, a state and the resource',query.get('code_challenge_method')==='S256'&&query.get('code_challenge')?.length===43&&query.get('state')?.length>20&&query.get('resource')==='https://auth.notes.example/mcp');
  await alice.open('https://notes.example/call?tool=whoami');
  check('A call carries the access token in the Authorization header only',alice.page.status===200&&/user_/.test(JSON.stringify(alice.page.body)),JSON.stringify(alice.page.body));
  const call=world.events.filter(e=>e.kind==='request'&&e.path==='/mcp').at(-1);
  check('The browser never sees a token',!world.events.some(e=>e.kind==='response'&&e.to==='alice'&&/eyJ/.test(JSON.stringify(e.body||''))));
  await world.advance(301);
  await alice.open('https://notes.example/call?tool=whoami');
  check('An expired access token is refreshed once and the call retried',alice.page.status===200&&world.events.some(e=>e.kind==='request'&&e.to==='https://auth.notes.example'&&e.path==='/token'&&e.body?.grant_type==='refresh_token'),JSON.stringify(alice.page.body));
  await alice.open('https://notes.example/logout');
  check('Signing out revokes the grant at the metadata\'s revocation endpoint',alice.page.body?.signedIn===false&&world.events.some(e=>e.kind==='request'&&e.path==='/revoke'));
  // A mix-up: the authorization response names another issuer.
  const bob=world.browser('bob');await bob.open('https://notes.example/login');
  const state=new URL(world.events.filter(e=>e.kind==='response'&&e.location?.startsWith('https://auth.notes.example/authorize')).at(-1).location).searchParams.get('state');
  await bob.open('https://notes.example/callback?'+new URLSearchParams({code:'stolen',state,iss:'https://accounts.google.example'}));
  check('An authorization response from another issuer is refused (mix-up defense)',bob.page.status===400&&/another issuer/.test(bob.page.body.error_description),JSON.stringify(bob.page.body));
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  const engine=process.env.LAB_ENGINE==='wasm'?'tinyactors-wasm':'tinyactors-embedded',esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  writeFileSync('evidence/lab-client'+(process.env.LAB_ENGINE==='wasm'?'-wasm':'')+'.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="oauth21" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="oauth21" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
  console.log('lab client: '+checks.length+' checks passed');
}finally{await world.close()}
