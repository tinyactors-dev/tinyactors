import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters,hash} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';

const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const profile of ['oauth21','oidc-dynamic']){
 const a=new DeterministicAdapters(),h=new Host(a),d=new Scenario(h,a);d.cfg=config(undefined,undefined,profile);
 const register=(redirect,kind='web')=>d.start('register',{redirect_uris:[redirect],application_type:kind,token_endpoint_auth_method:'none'}).then(r=>r.response);
 try{
  assert.equal((await register('https://rp.example/callback')).status,201);
  for(const uri of ['http://127.0.0.1:2345/callback','http://[::1]:2345/callback','http://localhost:2345/callback']){
   const denied=await register(uri);assert.equal(denied.status,400);assert.equal(denied.body.error,'invalid_redirect_uri');
   const native=await register(uri,'native');assert.equal(native.status,201);
   const response=(await d.start('authorize',{client_id:native.body.client_id,redirect_uri:uri,response_type:'code',scope:'mcp:read',prompt:'none',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',flow:uri,browserBinding:'browser',state:'native'})).response;
   assert.ok(isAuthorizationNavigation(response));assert.equal(authorizationURL(response).searchParams.get('error'),'login_required');
   const stored=(await a.perform('urn:corpo:store','get',{namespace:'clients',key:native.body.client_id},0))[1].value;
   await a.perform('urn:corpo:store','put',{namespace:'clients',key:native.body.client_id,value:{...stored,application_type:'web'}},0);
   const legacy=(await d.start('authorize',{client_id:native.body.client_id,redirect_uri:uri,response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',flow:uri+'/legacy',browserBinding:'browser'})).response;
   assert.equal(legacy.status,400);assert.equal(legacy.headers.Location,undefined);assert.equal(legacy.body.error,'invalid_request');
  }
  assert.equal((await register('http://remote.example/callback','native')).status,400);
  for(const scenario of ['redirect-web-http-denied','redirect-native-loopback','redirect-legacy-rejected'])results.push({scenario,engine,profile});
  console.log(engine+'/'+profile+': redirect transport policy passed');
 }finally{await h.close();a.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/redirect-transport.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
