import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import { startServer } from './server.mjs';
import { hash, random } from './adapters.mjs';
import { writeFileSync } from 'node:fs';
const app=await startServer({port:0});let cookie='';const observations=[];
async function request(path,options={}){
  const r=await fetch(app.origin+path,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...options.headers}});
  if(r.headers.has('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0];
  const text=await r.text();observations.push({method:options.method || 'GET',path:path.split('?')[0],status:r.status});
  return {status:r.status,location:r.headers.get('location'),text,body:r.headers.get('content-type')?.includes('application/json')?JSON.parse(text):null};
}
try {
  const metadata=await request('/.well-known/oauth-protected-resource/mcp');assert.equal(metadata.body.resource,app.origin+'/mcp');
  const registration=await request('/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({client_name:'HTTP MCP Client',redirect_uris:['https://mcp-client.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code']})});assert.equal(registration.status,201);
  const verifier=random(),state=random(),nonce=random();
  let r=await request('/authorize?'+new URLSearchParams({client_id:registration.body.client_id,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'mcp:read',resource:app.origin+'/mcp',code_challenge:hash(verifier),code_challenge_method:'S256',state}));assert.equal(r.status,302);
  r=await request(new URL(r.location).pathname+new URL(r.location).search);assert.equal(r.status,302);
  r=await request(new URL(r.location).pathname+new URL(r.location).search);assert.equal(r.status,200);assert.match(r.text,/Allow HTTP MCP Client/);
  const flow=r.text.match(/name="flow" value="([^"]+)"/)[1],csrf=r.text.match(/name="csrf" value="([^"]+)"/)[1];
  r=await request('/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow,csrf,approve:'yes'})});assert.equal(r.status,302);
  const redirect=new URL(r.location);assert.equal(redirect.searchParams.get('state'),state);
  const form={grant_type:'authorization_code',client_id:registration.body.client_id,redirect_uri:'https://mcp-client.example/callback',resource:app.origin+'/mcp',code:redirect.searchParams.get('code'),code_verifier:verifier};
  const tokens=await request('/token',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(form)});assert.equal(tokens.status,200);assert.ok(!Object.hasOwn(tokens.body,'id_token'));
  const mcp=await request('/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+tokens.body.access_token},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami',arguments:{}}})});assert.equal(mcp.status,200);assert.match(mcp.body.result.content[0].text,/^user_/);
  const replay=await request('/token',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(form)});assert.equal(replay.status,400);
  writeFileSync('evidence/http-results.json',JSON.stringify({status:'passed',google:'local signed fixture',observations},null,2));
  console.log('http: browser redirects, cookies, consent, tokens, authenticated MCP tool, replay rejection passed');
}finally{await app.close()}
