// The lab's world, end to end in Node on the lab's processors: a person's browser
// authorizes an application at an MCP provider, which logs her in at its upstream
// OpenID provider; the application redeems the code and calls the MCP resource.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
const tinyactors=await import(process.env.LAB_ENGINE==='wasm'?'@tinyactors/wasm':'@tinyactors/node');
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {hash} from './lab/crypto.mjs';

const names=readdirSync('charts').filter(n=>n.endsWith('.scxml'));
const image=await compileImage(tinyactors,names,path=>readFileSync(path,'utf8'));
const world=new World({tinyactors,image:image});
try{
  const idp=await world.provider('https://accounts.google.example',{profile:'oidc-dynamic',ownSignIn:true});
  const mcp=await world.provider('https://auth.notes.example',{profile:'oauth21',upstream:'https://accounts.google.example'});
  const callbacks=[];
  world.site('https://app.example',request=>{callbacks.push(request.url);return{status:200,headers:{'Content-Type':'text/plain'},body:'Signed in'}});
  const registered=await world.fetch('https://auth.notes.example/register',{method:'POST',from:'https://app.example',json:{client_name:'Notes app',redirect_uris:['https://app.example/callback'],token_endpoint_auth_method:'none'}});
  assert.equal(registered.status,201,JSON.stringify(registered.body));
  const client=registered.body,verifier='v'.repeat(43);
  const alice=world.browser('alice');
  await alice.open('https://auth.notes.example/authorize?'+new URLSearchParams({client_id:client.client_id,redirect_uri:'https://app.example/callback',response_type:'code',scope:'mcp:read',state:'app-state-1',code_challenge:await hash(verifier),code_challenge_method:'S256'}));
  assert.match(alice.page.url,/^https:\/\/accounts\.google\.example\/sign-in/,'the upstream provider sends alice to its login page: '+alice.page.url+' '+alice.page.status+' '+String(alice.page.body).slice(0,300));
  await alice.submit('Alice');
  assert.match(String(alice.page.body),/Allow/,'the upstream asks alice to consent to auth.notes.example: '+alice.page.url+' '+String(alice.page.body).slice(0,300));
  await alice.submit('Allow');
  assert.match(String(alice.page.body),/Notes app/,'auth.notes.example asks alice to consent to the app: '+alice.page.url+' '+String(alice.page.body).slice(0,400));
  await alice.submit('Allow');
  assert.equal(new URL(alice.page.url).origin,'https://app.example','alice lands at the app: '+alice.page.url);
  const callback=callbacks.at(-1);
  assert.equal(callback.searchParams.get('state'),'app-state-1');assert.equal(callback.searchParams.get('iss'),'https://auth.notes.example');
  const tokens=await world.fetch('https://auth.notes.example/token',{method:'POST',from:'https://app.example',form:{grant_type:'authorization_code',client_id:client.client_id,code:callback.searchParams.get('code'),code_verifier:verifier,redirect_uri:'https://app.example/callback'}});
  assert.equal(tokens.status,200,JSON.stringify(tokens.body));
  const whoami=await world.fetch('https://auth.notes.example/mcp',{method:'POST',from:'https://app.example',headers:{authorization:'Bearer '+tokens.body.access_token},json:{jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}}});
  assert.equal(whoami.status,200,JSON.stringify(whoami.body));
  const requests=world.events.filter(e=>e.kind==='request').map(e=>e.from+' -> '+e.to+' '+e.method+' '+e.path.split('?')[0]);
  console.log(requests.join('\n'));
  console.log('lab world: alice authorized the app at auth.notes.example through accounts.google.example in',requests.length,'requests; whoami:',JSON.stringify(whoami.body.result?.content?.[0]?.text));
}finally{await world.close()}
