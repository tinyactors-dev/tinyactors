import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';import {Adapters,config}from'./adapters.mjs';import{CLIHost,EmbeddedHost}from'./hosts.mjs';import{XStateHost}from'./xstate-runtime.mjs';import{Scenario}from'./exercise.mjs';
for(const[name,Type]of actorRuntimes([['cli',CLIHost],['tinyactors',EmbeddedHost],['xstate',XStateHost]])){
 const adapters=new Adapters(),host=new Type(adapters),driver=new Scenario(host,adapters);const perform=adapters.perform.bind(adapters);let failStatus=true;adapters.perform=async(type,event,data,session)=>{
  if(type==='urn:corpo:store'&&event==='get'&&data.namespace==='auth-budget')(()=>{throw Error('injected storage fault')})();
  if(type==='urn:corpo:crypto'&&event==='key-status'&&failStatus){failStatus=false;throw Error('injected key fault')}
  return perform(type,event,data,session);
 };
 try{await driver.register();const r=await driver.start('token',{client_id:driver.clientId,grant_type:'authorization_code',code:'invalid',code_verifier:'a'.repeat(43)});assert.equal(r.response.status,503);assert.equal(r.response.body.error,driver.cfg.issuer+'/errors/temporarily-unavailable');await host.spawn('maintenance',{cfg:config()});await host.idle();await host.advance(61);assert.ok(adapters.effects.some(e=>e.event==='key-maintain'));console.log(name+': child failure and maintenance retry passed')}finally{await host.close();adapters.close()}
}
