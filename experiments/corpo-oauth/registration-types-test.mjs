import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {Adapters,config} from './adapters.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {Scenario} from './exercise.mjs';

for(const [name,Type] of actorRuntimes([['cli',CLIHost],['tinyactors',EmbeddedHost],['xstate',XStateHost]])){
 const adapters=new Adapters(),host=new Type(adapters),driver=new Scenario(host,adapters);
 try{
  for(const [profile,expectedScopes] of [['oauth21',['mcp:read']],['oidc-dynamic',['openid','mcp:read','offline_access']]]){
   driver.cfg=config(undefined,undefined,profile);
   for(const extra of [{grant_types:null},{response_types:null},{scope:42},{client_name:false},{require_auth_time:'yes'},{contacts:[1]},{subject_type:''},{id_token_signed_response_alg:''},{userinfo_signed_response_alg:'none'}]){
    assert.equal((await driver.start('register',{redirect_uris:['https://rp.example/cb'],...extra})).response.status,400,profile+' '+JSON.stringify(extra));
   }
   const accepted=await driver.start('register',{redirect_uris:['https://rp.example/cb'],future_extension:{unrecognized:true},client_secret:'not-a-provider-credential'});
   assert.equal(accepted.response.status,201,profile);
   assert.equal(accepted.response.body.future_extension,undefined,profile);
   assert.notEqual(accepted.response.body.client_secret,'not-a-provider-credential',profile);
   assert.deepEqual(new Set(accepted.response.body.scope.split(' ')),new Set(expectedScopes),profile+' registered scope defaults');
  }
  console.log(name+': registration types, unsupported preferences, unknown metadata and distinct profile scope defaults passed');
 }finally{await host.close();adapters.close()}
}
