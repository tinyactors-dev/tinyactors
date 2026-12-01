import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters,hash} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const profile of ['oauth21','oidc-dynamic']){
 const a=new DeterministicAdapters(),h=new Host(a),d=new Scenario(h,a);d.cfg=config(undefined,undefined,profile);let serial=0;
 async function client(uri,kind){const r=(await d.start('register',{redirect_uris:Array.isArray(uri)?uri:[uri],application_type:kind,token_endpoint_auth_method:'none'})).response;assert.equal(r.status,201);return r.body.client_id}
 async function check(id,uri,accepted){
  const r=(await d.start('authorize',{client_id:id,redirect_uri:uri,response_type:'code',scope:'mcp:read',prompt:'none',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',flow:'match-'+(++serial),browserBinding:'browser',state:'state'})).response;
  if(accepted){assert.equal(r.status,302,uri);assert.ok(r.headers.Location.startsWith(uri+(uri.includes('?')?'&':'?')),'Authorization response preserves the exact registered redirect bytes');assert.equal(authorizationURL(r).searchParams.get('error'),'login_required')}
  else{assert.equal(r.status,400,uri);assert.equal(r.headers.Location,undefined,uri)}
 }
 try{
  for(const host of ['localhost','127.0.0.1','[::1]']){
   const base='http://'+host,tail='/callback?x=%2F&y=1',id=await client(base+':1234'+tail,'native');
   for(const prefix of [base+':1234',base+':5678',base])await check(id,prefix+tail,true);
   for(const uri of ['HTTP://'+host+':5678'+tail,base+':5678/Callback?x=%2F&y=1',base+':5678/callback?x=%2f&y=1',base+':5678/callback?y=1&x=%2F',base+':5678/callback?x=%2F&y=2',base+':5678'+tail+'#fragment'])await check(id,uri,false);
   if(host==='localhost')await check(id,'http://LOCALHOST:5678'+tail,false);
  }
  const custom='ee.example.app:/oauth/callback%2Fpart?return=%2Fhome&label=a%20b',fallback='ee.example.app:/fallback?return=%2Fhome';
  const nativeId=await client([custom,fallback],'native');
  await check(nativeId,custom,true);await check(nativeId,fallback,true);
  for(const changed of [
   'EE.EXAMPLE.APP:/oauth/callback%2Fpart?return=%2Fhome&label=a%20b',
   'ee.example.app:/oauth/Callback%2Fpart?return=%2Fhome&label=a%20b',
   'ee.example.app:/oauth/callback%2fpart?return=%2Fhome&label=a%20b',
   'ee.example.app:/oauth/callback/part?return=%2Fhome&label=a%20b',
   'ee.example.app:/oauth/./callback%2Fpart?return=%2Fhome&label=a%20b',
   'ee.example.app:/oauth/section/../callback%2Fpart?return=%2Fhome&label=a%20b',
   'ee.example.app:/oauth/%63allback%2Fpart?return=%2Fhome&label=a%20b',
   'ee.example.app:/oauth/callback%2Fpart?label=a%20b&return=%2Fhome',
   'ee.example.app:/oauth/callback%2Fpart?return=%2fhome&label=a%20b',
   'ee.example.app:/oauth/callback%2Fpart?return=%2Fhome&label=a+b',
   'ee.example.app:///oauth/callback%2Fpart?return=%2Fhome&label=a%20b',
  ])await check(nativeId,changed,false);
  const uri='https://rp.example/callback?x=%2F',id=await client(uri,'web');await check(id,uri,true);
  for(const changed of ['https://rp.example:443/callback?x=%2F','https://RP.example/callback?x=%2F','https://rp.example/Callback?x=%2F','https://rp.example/callback?x=%2f'])await check(id,changed,false);
  for(const scenario of ['redirect-native-port-only','redirect-native-no-normalization','redirect-web-exact','redirect-native-custom-exact'])results.push({scenario,engine,profile});
  console.log(engine+'/'+profile+': exact redirect matching passed');
 }finally{await h.close();a.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/redirect-match.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
