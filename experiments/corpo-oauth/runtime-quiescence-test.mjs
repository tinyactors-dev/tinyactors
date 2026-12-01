import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';

const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
async function bounded(work,label){let timer;try{return await Promise.race([work,new Promise((_,reject)=>{timer=setTimeout(()=>reject(Error(label+' did not return at mailbox quiescence')),1000)})]);}finally{clearTimeout(timer);}}
for(const profile of ['oauth21','oidc-dynamic'])for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 for(const mode of ['deadline','stop','close']){
  const adapters=new DeterministicAdapters(),host=new Type(adapters),driver=new Scenario(host,adapters);driver.cfg=config(undefined,undefined,profile);
  let held,release;const deferred=new Promise(resolve=>{release=resolve});
  try{
   const client=(await driver.start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'})).response.body;
   const perform=adapters.perform.bind(adapters);
   adapters.perform=async(type,event,data,session,options)=>{
    const result=await perform(type,event,data,session,options);
    if(!held&&type==='urn:corpo:store'&&event==='get'&&data.namespace==='clients'){
     held={session,result,signal:options?.signal};
     if(mode==='deadline')return new Promise(()=>{});
     await deferred;
    }
    return result;
   };
   const requestId=driver.id(),actor=await host.spawn('token',{cfg:driver.cfg,req:{requestId,client_id:client.client_id,grant_type:'authorization_code',code:'unknown-code',code_verifier:'a'.repeat(43),redirect_uri:client.redirect_uris[0]}});
   await bounded(host.idle(),engine+' '+mode+' idle');assert.ok(held,'A child processor request must be pending');assert.equal(adapters.responses.some(r=>r.requestId===requestId),false);
   if(mode==='deadline'){
    await bounded(host.advance(10),engine+' deadline advance');
    const replies=adapters.responses.filter(r=>r.requestId===requestId);assert.equal(replies.length,1);assert.equal(replies[0].status,503);
    assert.equal(held.signal?.aborted,true,'A timed-out child operation receives cancellation');
    assert.equal(host.work.pending.size,0,'Timed-out promises cannot remain in the host pending table');
    results.push({scenario:'runtime-never-settling',engine,profile});
   }else{
    if(mode==='stop')await bounded(host.stop(actor),engine+' stop');else await bounded(host.close(),engine+' close');
    assert.equal(held.signal?.aborted,true);const effects=adapters.effects.length;release();await new Promise(resolve=>setImmediate(resolve));
    if(mode==='stop')await bounded(host.idle(),engine+' stopped late reply');
    assert.equal(adapters.responses.some(r=>r.requestId===requestId),false,'A cancelled actor must not answer after late completion');assert.equal(adapters.effects.length,effects,'Late completion cannot resume chart effects');assert.equal(host.work.pending.size,0);
    if(mode==='stop'){await host.stop(actor);await assert.rejects(()=>host.send(actor,'request.deadline',{}));}
    results.push({scenario:mode==='stop'?'runtime-stop-late-reply':'runtime-close-pending',engine,profile});
   }
  }finally{release();await host.close();adapters.close();}
 }
 console.log(engine+'/'+profile+': mailbox quiescence, never-settling processors and cancelled late completion checks passed');
}
writeFileSync('evidence/runtime-quiescence.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
