import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters as Adapters,hash,NOW} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {authorizationURL,authorizationParams} from './testing/authorization-navigation.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {sxmlPath} from './toolchain.mjs';
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/authentication.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const profile of ['oauth21','oidc-dynamic']){
 const adapters=new Adapters(),host=new Host(adapters),driver=new Scenario(host,adapters),random=createTestEntropy('authentication/'+engine+'/'+profile),checks=[];
 driver.cfg={...config(undefined,undefined,profile),authenticationProcessor:'urn:corpo:authentication'};
 const check=(name,value)=>{assert.ok(value,engine+'/'+profile+': '+name);checks.push(name)};
 try{
  const registration=(await driver.start('register',{redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token'],response_types:['code']})).response;
  assert.equal(registration.status,201);const client=registration.body;
  const request=(extra={})=>({client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:profile==='oidc-dynamic'?'openid mcp:read':'mcp:read',state:random(),nonce:random(),code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',flow:random(),browserBinding:random(),...extra});
  async function begin(extra={}){const req=request(extra),start=await driver.start('authorize',req);assert.equal(start.response.body.view,'authentication_redirect');assert.equal(new URL(start.response.headers.Location).protocol,'https:');return{req,start,state:start.response.body.state}}
  async function authenticate(flow,identity={},injected={}){return driver.input(flow.start.actor,'authentication.callback',{state:flow.state,browserBinding:flow.req.browserBinding,code:adapters.issueAuthenticationCode(flow.state,identity),...injected})}
  async function approve(flow,response){assert.equal(response.body.view,'consent');return driver.input(flow.start.actor,'consent.submit',{csrf:response.body.csrf,browserBinding:flow.req.browserBinding,approve:true})}
  async function redeem(response){const code=authorizationURL(response).searchParams.get('code');assert.ok(code);return(await driver.start('token',{grant_type:'authorization_code',client_id:client.client_id,redirect_uri:client.redirect_uris[0],code,code_verifier:'v'.repeat(43)})).response}
  const fresh=await begin({prompt:'login'}),consent=await authenticate(fresh),issued=await redeem(await approve(fresh,consent));assert.equal(issued.status,200);
  if(profile==='oidc-dynamic')assert.equal((await adapters.verifyJWT('corpo',issued.body.id_token)).claims.auth_time,NOW);
  check('trusted asynchronous fresh authentication issues bound credentials',typeof issued.body.refresh_token==='string');
  check('consent discloses access and refresh lifetimes',consent.body.accessTokenLifetime===300&&consent.body.refreshTokenLifetime===2592000);
  for(const identity of [{auth_time:NOW-60,reauthenticated:true},{auth_time:NOW,reauthenticated:false}]){
   const flow=await begin({prompt:'login'}),response=await authenticate(flow,identity,{auth_time:NOW,subject:'attacker-injected',reauthenticated:true});
   check('callback fields cannot fabricate fresh authentication',authorizationParams(response).get('error')==='login_required'&&authorizationParams(response).get('code')===null);
  }
  for(const identity of [{issuer:'https://foreign.example'},{subject:'non-ascii-\u00e4'},{subject:'x'.repeat(256)},{auth_time:NOW+1}]){
   const flow=await begin(),response=await authenticate(flow,identity);assert.equal(authorizationParams(response).get('error'),'server_error');assert.equal(authorizationParams(response).get('code'),null);
  }
  check('trusted identities require exact issuer bounded ASCII subject and nonfuture time',true);
  for(const changed of [{state:'wrong-state'},{browserBinding:'wrong-browser'}]){
   const flow=await begin(),effects=adapters.effects.length,response=await driver.input(flow.start.actor,'authentication.callback',{state:flow.state,browserBinding:flow.req.browserBinding,code:adapters.issueAuthenticationCode(flow.state),...changed});
   assert.ok(response.status>=400);assert.ok(!adapters.effects.slice(effects).some(e=>e.event==='authentication.complete'));
  }
  check('unbound callbacks never reach trusted completion or client navigation',true);
  const before=(await driver.start('token',{grant_type:'refresh_token',client_id:client.client_id,refresh_token:issued.body.refresh_token})).response;assert.equal(before.status,200);
  await adapters.perform('urn:corpo:store','put',{namespace:'sessions',key:fresh.req.browserBinding,value:{id:'replacement-epoch',subject:'replacement',expires:NOW+3600}},0);
  const after=(await driver.start('token',{grant_type:'refresh_token',client_id:client.client_id,refresh_token:before.body.refresh_token})).response;
  check('browser refresh requires the same active login session epoch',after.status===400&&after.body.error==='invalid_grant');
  // docs/PLAN.md decision 12: the error of a known client with a valid redirect
  // URI goes back to it by redirect (OAuth 2.1 4.1.2.1), once the user has
  // signed in (OAuth 2.1 7.12.2: authenticate first), never to an error page.
  const signedInError=async extra=>{const req=request(extra),start=await driver.start('authorize',req);const before=start.response;const after=before.body?.view==='authentication_redirect'?await authenticate({req,start,state:before.body.state}):null;return{req,before,after}};
  const toClient=response=>response?.status===302&&typeof response.headers.Location==='string'&&response.headers.Location.startsWith(client.redirect_uris[0]);
  const invalid=await signedInError({resource:'https://unrecognized.example'});
  check('a bad request of a known client is not redirected to it before the user is authenticated',invalid.before.body.view==='authentication_redirect'&&!toClient(invalid.before)&&invalid.before.headers.Location!==undefined&&!invalid.before.headers.Location.includes('invalid_target'));
  check('interactive request errors reach the client by redirect after the user signed in, with state and iss',toClient(invalid.after)&&authorizationParams(invalid.after).get('error')==='invalid_target'&&authorizationParams(invalid.after).get('code')===null&&authorizationParams(invalid.after).get('state')===invalid.req.state&&authorizationParams(invalid.after).get('iss')!==null);
  const silent=await driver.start('authorize',request({resource:'https://unrecognized.example',prompt:'none'}));
  check('valid silent requests may return protocol errors directly',silent.response.status===302&&authorizationParams(silent.response).get('error')==='invalid_target');
  const malformedSilent=await signedInError({prompt:'none consent'});
  check('invalid mixed silent prompts cannot bypass sign-in before their error redirect',malformedSilent.before.body.view==='authentication_redirect'&&!toClient(malformedSilent.before)&&toClient(malformedSilent.after)&&authorizationParams(malformedSilent.after).get('error')==='invalid_request');
  // Native UI processors may complete start directly without a browser round trip.
  const receive=adapters.receive.bind(adapters);adapters.receive=async(type,event,data,session)=>type==='urn:corpo:authentication'&&event==='authentication.start'?['authentication.started',{state:data.state,ok:true,issuer:data.issuer,subject:'direct-native-ui-user',auth_time:NOW,reauthenticated:true}]:receive(type,event,data,session);
  const direct=await driver.start('authorize',request({prompt:'login'}));
  check('native UI processors can return a trusted direct identity',direct.response.body.view==='consent');
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing declared check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared check '+name);
  results.push({engine,profile,checks});console.log(engine+'/'+profile+': trusted authentication and session-bound refresh checks passed');
 }finally{await host.close();adapters.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/authentication.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
