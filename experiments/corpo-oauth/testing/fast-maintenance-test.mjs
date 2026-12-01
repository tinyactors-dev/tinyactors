import assert from 'node:assert/strict';
import {writeFileSync,testProfiles} from './test-tools.mjs';
import {EmbeddedHost} from '../hosts.mjs';
import {DeterministicAdapters,NOW} from './deterministic-adapters.mjs';
import {config} from './scenario-config.mjs';
const results=[];
for(const profile of testProfiles(['oauth21','oidc-dynamic'])){
 const adapters=new DeterministicAdapters(),host=new EmbeddedHost(adapters);
 try{
  await adapters.perform('urn:corpo:store','put',{namespace:'auth-budget',key:'expired',value:{expires:NOW-1}},0);
  const actor=await host.spawn('maintenance',{cfg:config(undefined,undefined,profile)});await host.idle();
  assert.equal((await adapters.perform('urn:corpo:store','get',{namespace:'auth-budget',key:'expired'},0))[1].found,false);
  const original=adapters.signingKeys.current;adapters.time=NOW+86400;await host.advance(60);
  assert.notEqual(adapters.signingKeys.current,original);assert.ok(adapters.signingKeys.jwks().some(k=>k.kid===original));
  await host.advance(600);assert.ok(!adapters.signingKeys.jwks().some(k=>k.kid===original));
  assert.ok((await host.state(actor)).value);results.push({scenario:'fast-maintenance-rotation',engine:'tinyactors-embedded',profile});
 }finally{await host.close();adapters.close()}
}
const fingerprint=globalThis[Symbol.for('corpo.fast-tests')].fingerprint;
writeFileSync('evidence/fast-maintenance.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
console.log('TinyActors deterministic maintenance: rotation, retention and budget collection passed');
