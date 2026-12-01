import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';import {Adapters,config} from './adapters.mjs';import {CLIHost,EmbeddedHost} from './hosts.mjs';import {XStateHost} from './xstate-runtime.mjs';import {Scenario} from './exercise.mjs';
for(const [name,Type] of actorRuntimes([['cli',CLIHost],['tinyactors',EmbeddedHost],['xstate',XStateHost]])){
 const adapters=new Adapters(),host=new Type(adapters),driver=new Scenario(host,adapters);driver.cfg.authAttemptsPerMinute=2;
 try{const reg=await driver.start('register',{redirect_uris:['https://rp.example/cb']});const c=reg.response.body;const req={grant_type:'authorization_code',client_id:c.client_id,authMethod:'client_secret_basic',client_secret:'bad',code:'none',code_verifier:'a'.repeat(43)};
 for(let i=0;i<2;i++)assert.equal((await driver.start('token',req)).response.body.error,'invalid_client');
 assert.equal((await driver.start('token',{...req,client_secret:c.client_secret})).response.body.error,'invalid_client');await host.advance(61);
 assert.equal((await driver.start('token',{...req,client_secret:c.client_secret})).response.body.error,'invalid_grant');console.log(name+': durable authentication budget and recovery passed');
 }finally{await host.close();adapters.close()}
}
