import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL} from './testing/authorization-navigation.mjs';
// This audits wiring to Node's documented CSPRNG; it is not a statistical entropy
// estimator or an independent audit of OpenSSL, the operating system, or seeding.
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import {syncBuiltinESMExports} from 'node:module';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {Adapters,config,random,hash,NOW} from './adapters.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const original=crypto.randomBytes,draws=[];let fail=false;
crypto.randomBytes=function(size,...args){if(fail)throw Error('injected-csprng-unavailable');const bytes=original.call(this,size,...args);draws.push({size,bytes:Buffer.from(bytes)});return bytes};syncBuiltinESMExports();
const checkValue=(value,draw)=>{assert.equal(draw.size,32);assert.equal(draw.bytes.length,32);assert.match(value,/^[A-Za-z0-9_-]{43}$/);assert.equal(value,draw.bytes.toString('base64url'));assert.equal(Buffer.from(value,'base64url').length,32);assert.equal(value.includes('='),false)};
try{
 const before=draws.length,values=Array.from({length:16},random);assert.equal(draws.length-before,16);for(let i=0;i<values.length;i++)checkValue(values[i],draws[before+i]);assert.equal(new Set(values).size,values.length,'Distinct-draw sanity only, not statistical proof');
 for(const profile of ['oauth21','oidc-dynamic'])for(const[engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
  const failures=[],a=new Adapters({now:()=>NOW,onFailure:f=>failures.push(f)}),h=new Type(a),cfg=config(undefined,undefined,profile);let generated;
  const originalPerform=a.perform.bind(a);a.perform=async(type,event,data,session)=>{const reply=await originalPerform(type,event,data,session);if(type==='urn:corpo:crypto'&&event==='random'&&data.count===3)generated=reply[1].values;return reply};
  try{
   const start=draws.length;await h.spawn('google-login',{cfg,req:{requestId:'entropy-login',browserBinding:'entropy-browser'}});await h.idle();
   assert.equal(a.responses.length,1);assert.equal(a.responses[0].status,302);assert.equal(generated.length,3);assert.equal(draws.length-start,3);generated.forEach((value,i)=>checkValue(value,draws[start+i]));
   const upstream=authorizationURL(a.responses[0]);assert.equal(upstream.searchParams.get('state'),generated[0]);assert.equal(upstream.searchParams.get('nonce'),generated[1]);assert.equal(upstream.searchParams.get('code_challenge'),hash(generated[2]));assert.equal(upstream.searchParams.get('code_challenge_method'),'S256');assert.equal(upstream.searchParams.has('code_verifier'),false);assert.equal(upstream.href.includes(generated[2]),false);
   const direct=draws.length,reply=await a.perform('urn:corpo:crypto','random',{count:4},0);assert.equal(draws.length-direct,4);reply[1].values.forEach((value,i)=>checkValue(value,draws[direct+i]));
   fail=true;assert.throws(random,/injected-csprng-unavailable/);await assert.rejects(a.perform('urn:corpo:crypto','random',{count:1},0),/injected-csprng-unavailable/);
   const marker=a.responses.length,effectMarker=a.effects.length;await h.spawn('register',{cfg,req:{requestId:'failed-entropy-register',redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none'}});await h.idle();
   const response=a.responses.slice(marker);assert.equal(response.length,1);assert.equal(response[0].status,503);assert.equal(response[0].body.error,'temporarily_unavailable');assert.equal(response[0].body.client_id,undefined);assert.equal(response[0].body.client_secret,undefined);
   assert.ok(failures.some(f=>f.type==='urn:corpo:crypto'&&f.event==='random'));assert.equal(a.effects.slice(effectMarker).some(e=>e.type==='urn:corpo:store'&&['insert','put','cas'].includes(e.event)),false);fail=false;
   results.push({engine,profile});console.log(engine+'/'+profile+': actual 32-byte CSPRNG wiring, S256 upstream verifier, and fail-closed entropy error passed');
  }finally{fail=false;await h.close();a.close()}
 }
}finally{crypto.randomBytes=original;syncBuiltinESMExports()}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during entropy audit');
const scenarios=['entropy-byte-encoding','entropy-upstream-pkce','entropy-failure-closed'];
writeFileSync('evidence/entropy-processor.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.flatMap(r=>scenarios.map(id=>'<t:result scenario="'+id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="1"/>')).join('')+'</t:results>');
