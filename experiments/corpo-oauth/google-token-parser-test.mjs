// Integration check of the actual HTTP processor's token-response parse boundary.
// Fetch is a local stand-in; this test makes no network requests and does not
// establish Google deployment, TLS or signature-validation correctness.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {Adapters,NOW} from './adapters.mjs';
const previousFetch=globalThis.fetch,previousSecret=process.env.GOOGLE_CLIENT_SECRET;
const adapters=new Adapters({liveGoogle:true,now:()=>NOW});
let text='',status=200,requests=0,contentType='application/json',length=null;
process.env.GOOGLE_CLIENT_SECRET='local-parser-fixture';
globalThis.fetch=async(url,options)=>{assert.equal(url,'https://oauth2.googleapis.com/token');assert.equal(options.redirect,'manual');assert.equal(options.headers.Accept,'application/json');assert.equal(options.body.get('client_secret'),'local-parser-fixture');requests++;return new Response(text,{status,headers:{'Content-Type':contentType,...(length===null?{}:{'Content-Length':length})}})};
const call=extra=>adapters.perform('urn:corpo:http','http.fetch',{url:'https://oauth2.googleapis.com/token',method:'POST',form:{grant_type:'authorization_code',code:'parser-fixture'},credentialRef:'google-client-secret',...extra},1);
let assertions=0;
try{
 text='{"access_token":"a","id_token":"i","token_type":"bEaReR","future_extension":{"value":true}}';
 let reply=await call();assert.equal(reply[0],'http.fetched');assert.equal(reply[1].body.access_token,'a');assert.equal(reply[1].body.future_extension.value,true);assertions++;
 for(const [label,raw] of [
  ['duplicate access token','{"access_token":"a","access_token":"b","id_token":"i","token_type":"Bearer"}'],
  ['duplicate ID token','{"access_token":"a","id_token":"i","id_token":"other","token_type":"Bearer"}'],
  ['duplicate token type','{"access_token":"a","id_token":"i","token_type":"Bearer","token_type":"MAC"}'],
  ['duplicate error','{"error":"access_denied","error":"server_error"}'],
  ['escaped duplicate parameter','{"access_token":"a","\\u0061ccess_token":"b","id_token":"i","token_type":"Bearer"}'],
  ['malformed response JSON','{"access_token":']
 ]){text=raw;await assert.rejects(call(),Error,label);assertions++;}
 status=400;text='{"error":"invalid_grant"}';reply=await call();assert.equal(reply[1].status,400);assert.equal(reply[1].body.error,'invalid_grant');assertions++;
 assert.equal(requests,8);
 status=200;text='{"access_token":"a","id_token":"i","token_type":"Bearer"}';contentType='Application/JSON; charset=UTF-8';await call();assertions++;
 for(const type of ['text/plain','text/html','application/jwt']){contentType=type;await assert.rejects(call(),Error);assertions++;}
 contentType='application/json';text=new Uint8Array([123,34,120,34,58,34,255,34,125]);await assert.rejects(call(),Error);assertions++;
 text='{"future_extension":"'+'x'.repeat(256*1024)+'"}';await assert.rejects(call(),Error);assertions++;
 text='{}';length=String(256*1024+1);await assert.rejects(call(),Error);length=null;assertions++;
 const beforeDestination= requests;
 for(const extra of [{url:'http://oauth2.googleapis.com/token'},{url:'https://attacker.example/token'},{method:'GET'},{credentialRef:'other-secret'}]){await assert.rejects(call(extra),Error);assertions++;}
 assert.equal(requests,beforeDestination,'Invalid destinations must fail before fetch or credential disclosure');
}finally{adapters.close();globalThis.fetch=previousFetch;if(previousSecret===undefined)delete process.env.GOOGLE_CLIENT_SECRET;else process.env.GOOGLE_CLIENT_SECRET=previousSecret}
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
writeFileSync('evidence/google-token-parser.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'"><t:result scenario="google-token-json-duplicates" engine="node-processor" status="passed" assertions="'+assertions+'"/></t:results>');
console.log('Actual Google token-response parser: '+assertions+' fixture checks passed; duplicate parameters are rejected before JSON information is lost');
