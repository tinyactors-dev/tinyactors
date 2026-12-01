import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {sxmlPath} from './toolchain.mjs';

execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd','scenarios/auth-compliance.xml']);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/auth-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const actorRuntime of ['tinyactors','xstate']){
 const app=await startServer({port:0,actorRuntime,authorizationProfile:profile}),checks=[];
 const check=(name,value)=>{assert.ok(value,actorRuntime+' / '+name);checks.push(name)};
 async function register(method){
  const r=await fetch(app.origin+'/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:method})});
  assert.equal(r.status,201);return r.json();
 }
 const basic=(client,secret=client.client_secret)=>'Basic '+Buffer.from(encodeURIComponent(client.client_id)+':'+encodeURIComponent(secret)).toString('base64');
 try{
  const basicClient=await register('client_secret_basic'),postClient=await register('client_secret_post'),publicClient=await register('none');
  const methods=await fetch(app.origin+'/.well-known/oauth-authorization-server').then(r=>r.json());
  check('Unsupported HTTP schemes remain unadvertised',JSON.stringify(methods.token_endpoint_auth_methods_supported)==='["none","client_secret_basic","client_secret_post"]');
  for(const endpoint of ['/token','/revoke','/introspect']){
   const prefix=endpoint.slice(1)+': ',ordinaryStatus=endpoint==='/introspect'?401:400,ordinaryChallenge=endpoint==='/introspect'?'Basic realm="corpo"':null;
   const observed=[],marker='fixture_unaccepted_credential';
   async function request({header,fields={},rawBody}){
    const payload={client_id:basicClient.client_id,...(endpoint==='/token'?{grant_type:'authorization_code',code:'fixture-unknown-code',code_verifier:'v'.repeat(43)}:{token:'fixture-unknown-token'}),...fields};
    for(const key of Object.keys(payload))if(payload[key]===undefined)delete payload[key];
    const response=await fetch(app.origin+endpoint,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded',...(header!==undefined?{Authorization:header}:{})},body:rawBody??new URLSearchParams(payload)});
    const body=await response.text(),headers=Object.fromEntries(response.headers);observed.push({body,headers});
    return {status:response.status,challenge:response.headers.get('www-authenticate'),body:body?JSON.parse(body):{}};
   }
   async function denied(name,options,status,error,challenge){
    const r=await request(options);
    check(prefix+name,r.status===status&&r.body.error===error&&r.challenge===challenge&&Object.keys(r.body).length===1);
   }
   await denied('unknown Basic client is invalid_client with matching challenge',{header:'Basic '+Buffer.from('fixture_unknown_client:'+marker).toString('base64'),fields:{client_id:undefined}},401,'invalid_client','Basic realm="corpo"');
   await denied('wrong Basic secret is invalid_client with matching challenge',{header:basic(basicClient,marker)},401,'invalid_client','Basic realm="corpo"');
   await denied('wrong POST secret follows endpoint authentication status',{fields:{client_id:postClient.client_id,client_secret:marker}},ordinaryStatus,'invalid_client',ordinaryChallenge);
   await denied('unsupported Bearer scheme is invalid_client with matching challenge',{header:'Bearer '+marker},401,'invalid_client','Bearer realm="corpo"');
   await denied('unsupported Digest auth-params are invalid_client',{header:'Digest username="'+marker+'", realm="fixture"'},401,'invalid_client','Digest realm="corpo"');
   await denied('valid custom HTTP scheme is invalid_client with matching challenge',{header:'Fixture-Auth '+marker},401,'invalid_client','Fixture-Auth realm="corpo"');
   await denied('bare unsupported scheme is rejected as authentication failure',{header:'Negotiate'},401,'invalid_client','Negotiate realm="corpo"');
   await denied('unsupported header cannot downgrade to public none authentication',{header:'Bearer '+marker,fields:{client_id:publicClient.client_id}},401,'invalid_client','Bearer realm="corpo"');
   await denied('malformed Basic credentials are invalid_request',{header:'Basic not-valid!'},400,'invalid_request',null);
   await denied('Basic credentials without colon are invalid_request',{header:'Basic '+Buffer.from(marker).toString('base64')},400,'invalid_request',null);
   await denied('malformed unsupported credentials are invalid_request',{header:'Bearer '+marker+' extra'},400,'invalid_request',null);
   await denied('invalid HTTP scheme characters are invalid_request',{header:'@Bearer '+marker},400,'invalid_request',null);
   await denied('Basic plus POST secret is invalid_request',{header:basic(basicClient,marker),fields:{client_secret:marker}},400,'invalid_request',null);
   await denied('unsupported header plus POST secret is invalid_request',{header:'Bearer '+marker,fields:{client_secret:marker}},400,'invalid_request',null);
   await denied('empty Basic secret remains an authentication failure',{header:basic(basicClient,'')},401,'invalid_client','Basic realm="corpo"');
   await denied('empty POST secret is omitted and cannot authenticate',{fields:{client_id:postClient.client_id,client_secret:''}},ordinaryStatus,'invalid_client',ordinaryChallenge);
   await denied('missing confidential credentials cannot authenticate',{},ordinaryStatus,'invalid_client',ordinaryChallenge);
   if(endpoint==='/introspect')await denied('public none client cannot authorize introspection',{fields:{client_id:publicClient.client_id}},401,'invalid_client','Basic realm="corpo"');
   await denied('repeated form credentials remain invalid_request',{rawBody:'client_id='+encodeURIComponent(postClient.client_id)+'&client_secret='+marker+'&client_secret='+marker},400,'invalid_request',null);
   for(const [name,options] of [['valid Basic credentials are not rejected',{header:basic(basicClient)}],['valid POST credentials are not rejected',{fields:{client_id:postClient.client_id,client_secret:postClient.client_secret}}]]){
    const r=await request(options);
    check(prefix+name,r.challenge===null&&(endpoint==='/token'?r.status===400&&r.body.error==='invalid_grant':r.status===200&&(endpoint==='/revoke'?Object.keys(r.body).length===0:r.body.active===false)));
   }
   check(prefix+'authentication responses never echo supplied credentials',observed.every(r=>{const visible=r.body+JSON.stringify(r.headers);return ![marker,basicClient.client_secret,postClient.client_secret,Buffer.from('fixture_unknown_client:'+marker).toString('base64')].some(secret=>visible.includes(secret))}));
  }
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing XML assertion '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared XML assertion '+name);
  const engine=actorRuntime==='tinyactors'?'tinyactors-embedded':'xstate';results.push({engine,profile,checks});console.log(profile+' / '+engine+': '+checks.length+' real HTTP authentication assertions passed');
 }finally{await app.close()}
}
const esc=v=>String(v).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/auth-compliance.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
