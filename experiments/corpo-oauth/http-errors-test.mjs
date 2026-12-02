import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import {isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import http from 'node:http';
import assert from 'node:assert/strict';
import {randomBytes,createHash} from 'node:crypto';
import { writeFileSync } from 'node:fs';
import { startServer } from './server.mjs';
const app=await startServer({port:0});const checks=[];
const check=(name,result)=>{assert.ok(result,name);checks.push(name)};
async function post(path,body,contentType='application/x-www-form-urlencoded',extra={}){return fetch(app.origin+path,{method:'POST',headers:{'Content-Type':contentType,...extra},body,redirect:'manual'})}
try{
 check('malformed percent encoding rejected',(await post('/token','client_id=%ZZ')).status===400);
 check('duplicate form parameters rejected',(await post('/token','grant_type=authorization_code&client_id=a&client_id=b')).status===400);
 check('duplicate JSON metadata members rejected',(await post('/register','{"redirect_uris":["https://a.example"],"redirect_uris":["https://b.example"]}','application/json')).status===400);
 check('token endpoint rejects JSON bodies',(await post('/token','{}','application/json')).status===415);
 check('registration endpoint requires JSON',(await post('/register','x=y')).status===415);
 const bad=await post('/register','{"redirect_uris":["https://client.example/cb"],"__proto__":{"client_id":"attacker"}}','application/json');const created=await bad.json();
 check('prototype-shaped metadata cannot assign credentials',bad.status===201 && created.client_id!=='attacker');
 const malformed=await post('/token','grant_type=authorization_code','application/x-www-form-urlencoded',{Authorization:'Basic not-valid!'});check('malformed Basic credentials rejected',malformed.status===400);
 const multiple=await post('/token','grant_type=authorization_code&client_secret=x','application/x-www-form-urlencoded',{Authorization:'Basic '+Buffer.from('x:y').toString('base64')});check('multiple client authentication mechanisms rejected',multiple.status===400);
 check('wrong Host header rejected',await new Promise(resolve=>{const q=http.request(app.origin+'/.well-known/openid-configuration',{headers:{Host:'evil.example'}},r=>{r.resume();resolve(r.statusCode===400)});q.end()}));
 check('unsupported MCP GET returns 405',(await fetch(app.origin+'/mcp')).status===405);
 const c=await post('/register',JSON.stringify({redirect_uris:['https://client.example/cb'],token_endpoint_auth_method:'none'}),'application/json').then(r=>r.json());
 const unsupported=await post('/token',new URLSearchParams({client_id:c.client_id,grant_type:'password'}));check('unsupported grant rejected with OAuth error',(await unsupported.json()).error==='unsupported_grant_type');
 const missing=await post('/token',new URLSearchParams({client_id:c.client_id}));check('missing grant_type rejected as invalid_request',(await missing.json()).error==='invalid_request');
 const verifier=randomBytes(32).toString('base64url');
 const auth=new URLSearchParams({client_id:c.client_id,redirect_uri:'https://client.example/cb',response_type:'code',scope:'mcp:read',code_challenge:createHash('sha256').update(verifier).digest('base64url'),code_challenge_method:'S256'});
 const authorize=async params=>fetch(app.origin+'/authorize?'+params,{redirect:'manual'});
 const unknown=new URLSearchParams(auth);unknown.append('future_extension','a');unknown.append('future_extension','b');
 check('repeated unknown authorization parameters ignored',(await authorize(unknown)).status===302);
 const repeated=new URLSearchParams(auth);repeated.append('resource',app.origin+'/mcp');repeated.append('resource',app.origin+'/mcp');
 const same=await authorize(repeated);check('repeated identical resources accepted',isAuthorizationNavigation(same) && new URL(same.headers.get('Location')).pathname==='/__mock/google');
 const mixed=new URLSearchParams(repeated);mixed.append('resource','https://other.example/mcp');
 // The error goes back to the client after the user signed in (docs/PLAN.md
 // decision 12): through the local Google fixture, with the browser's cookie.
 const signedIn=async params=>{
  const first=await authorize(params),cookie=(first.headers.getSetCookie?.()||[]).map(c=>c.split(';')[0]).join('; '),login=first.headers.get('location');
  if(first.status!==302||!login||new URL(login,app.origin).pathname!=='/__mock/google')return{first,after:null};
  const mock=await fetch(new URL(login,app.origin),{redirect:'manual'});
  const after=await fetch(new URL(mock.headers.get('location'),app.origin),{redirect:'manual',headers:{Cookie:cookie}});
  return{first,after};
 };
 const incompatible=await signedIn(mixed),incompatibleTarget=incompatible.after?.headers.get('location');
 check('multiple unsupported targets return invalid_target',!incompatible.first.headers.get('location')?.startsWith('https://client.example/') && incompatible.after?.status===302 && incompatibleTarget?.startsWith('https://client.example/cb?') && new URL(incompatibleTarget).searchParams.get('error')==='invalid_target' && !new URL(incompatibleTarget).searchParams.has('code'));
 const empty=new URLSearchParams(auth);empty.set('resource','');check('empty resource treated as omitted',(await authorize(empty)).status===302);
 const duplicate=new URLSearchParams(auth);duplicate.append('scope','openid');check('duplicate recognized authorization parameter rejected',(await authorize(duplicate)).status===400);
 const repeatedToken=await post('/token','client_id='+c.client_id+'&grant_type=password&extension=a&extension=b');check('repeated unknown token parameters ignored',(await repeatedToken.json()).error==='unsupported_grant_type');
 const navigation=await post('/authorize',auth,'application/x-www-form-urlencoded',{Origin:'https://client.example'});
 check('cross-site POST authorization navigation accepted without CORS',navigation.status===303 && !navigation.headers.has('Access-Control-Allow-Origin'));
 const invalidOrigin=await fetch(app.origin+'/mcp',{headers:{Origin:'https://evil.example'}});check('MCP origin rejection precedes method rejection',invalidOrigin.status===403);
 const method=await fetch(app.origin+'/mcp',{headers:{Origin:app.origin}});check('MCP unsupported method includes Allow',method.status===405 && method.headers.get('Allow')==='POST');
 const tokenGet=await fetch(app.origin+'/token');check('token GET rejected with Allow POST',tokenGet.status===405 && tokenGet.headers.get('Allow')==='POST');
 check('wrong Host preflight rejected',await new Promise(resolve=>{const q=http.request(app.origin+'/token',{method:'OPTIONS',headers:{Host:'evil.example',Origin:'https://client.example'}},r=>{r.resume();resolve(r.statusCode===400)});q.end()}));
 writeFileSync('evidence/http-errors-results.json',JSON.stringify({status:'passed',checks},null,2));console.log('http: '+checks.length+' parser and endpoint checks passed');
}finally{await app.close()}
