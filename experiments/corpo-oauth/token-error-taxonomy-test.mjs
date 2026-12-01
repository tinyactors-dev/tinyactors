import {authorizationURL} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters,hash} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';

const started=performance.now(),fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const standard=new Set(['invalid_request','invalid_client','invalid_grant','unauthorized_client','unsupported_grant_type','invalid_scope']);
const marker='untrusted-"\\\r\n雪',verifier='v'.repeat(43);
for(const profile of ['oauth21','oidc-dynamic']){
 const adapters=new DeterministicAdapters(),host=new EmbeddedHost(adapters),driver=new Scenario(host,adapters);driver.cfg=config(undefined,undefined,profile);
 const observed=new Set(),start=async(chart,input)=>(await driver.start(chart,input)).response;
 const register=async(method='none',refresh=false)=>{
  const response=await start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:method,grant_types:refresh?['authorization_code','refresh_token']:['authorization_code']});
  assert.equal(response.status,201);return response.body;
 };
 function expect(response,error,status=400,challenge){
  assert.equal(response.status,status);assert.deepEqual(response.body,{error});
  assert.equal(typeof response.body.error,'string');assert.match(response.body.error,/^[\x20-\x21\x23-\x5b\x5d-\x7e]+$/);
  assert.equal(response.headers['WWW-Authenticate'],challenge);
  assert.deepEqual(JSON.parse(JSON.stringify(response.body)),{error});
  for(const value of [...Object.values(response.body),...Object.values(response.headers)])if(typeof value==='string')assert.ok(!value.includes(marker));
  return response;
 }
 try{
  const client=await register(),basic=await register('client_secret_basic'),post=await register('client_secret_post'),refreshClient=await register('none',true);
  const common={client_id:client.client_id,grant_type:'authorization_code',code:marker,code_verifier:verifier,redirect_uri:client.redirect_uris[0]};
  const cases=[
   ['invalid_request',{...common,code:undefined,code_verifier:marker}],
   ['invalid_client',{...common,client_id:post.client_id,authMethod:'client_secret_post',client_secret:marker}],
   ['invalid_grant',common],
   ['unauthorized_client',{client_id:client.client_id,grant_type:'refresh_token',refresh_token:marker}],
   ['unsupported_grant_type',{...common,grant_type:marker}],
  ];
  for(const [error,input] of cases){expect(await start('token',input),error);assert.ok(standard.has(error));observed.add(error);}
  expect(await start('token',{...common,client_id:basic.client_id,authMethod:'client_secret_basic',client_secret:marker}),'invalid_client',401,'Basic realm="corpo"');
  const request={client_id:refreshClient.client_id,redirect_uri:refreshClient.redirect_uris[0],response_type:'code',scope:'mcp:read',code_challenge:hash(verifier),code_challenge_method:'S256',prompt:'consent',browserBinding:'taxonomy-browser',flow:'taxonomy-flow'};
  const flow=await driver.start('authorize',request),google=authorizationURL(flow.response);
  const googleCode=adapters.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'));
  const consent=await driver.input(flow.actor,'google.callback',{state:google.searchParams.get('state'),browserBinding:request.browserBinding,code:googleCode});assert.equal(consent.body.view,'consent');
  const accepted=await driver.input(flow.actor,'consent.submit',{csrf:consent.body.csrf,browserBinding:request.browserBinding,approve:true});assert.equal(accepted.status,302);
  const tokens=await start('token',{client_id:refreshClient.client_id,grant_type:'authorization_code',code:authorizationURL(accepted).searchParams.get('code'),code_verifier:verifier,redirect_uri:request.redirect_uri});assert.equal(tokens.status,200);
  expect(await start('token',{client_id:refreshClient.client_id,grant_type:'refresh_token',refresh_token:tokens.body.refresh_token,scope:'mcp:read '+marker}),'invalid_scope');observed.add('invalid_scope');
  assert.deepEqual([...observed].sort(),[...standard].sort());
  // A registered resource extension and a private availability extension are explicit separate
  // controls. Neither is counted as one of the six standard protocol errors.
  expect(await start('token',{...common,resource:'https://unrelated.example/resource'}),'invalid_target');
  assert.ok(!standard.has('invalid_target'));
  const perform=adapters.perform.bind(adapters);adapters.perform=async(type,event,data,session)=>{
   if(type==='urn:corpo:store'&&event==='get'&&data.namespace==='clients')throw Error(marker);
   return perform(type,event,data,session);
  };
  const originalConfig=driver.cfg;
  try{
   for(const issuer of [originalConfig.issuer,'https://alternate-issuer.example']){
    driver.cfg={...originalConfig,issuer};
    const input={...common,requestId:driver.id()},actor=host.host.spawn('token',{params:{cfg:driver.cfg,req:input}}),completion=actor.done;
    await host.idle();
    const error=issuer+'/errors/temporarily-unavailable';
    expect(driver.response(input.requestId),error,503);
    const uri=new URL(error);assert.equal(uri.origin,issuer);assert.equal(uri.pathname,'/errors/temporarily-unavailable');assert.equal(uri.search,'');assert.equal(uri.hash,'');assert.equal(uri.username,'');assert.equal(uri.password,'');
    assert.ok(!standard.has(error));assert.deepEqual(await completion,{ok:false,error:'temporarily_unavailable'});
   }
  }finally{driver.cfg=originalConfig;adapters.perform=perform;}

  for(const scenario of ['token-six-standard-errors','token-basic-error-distinction','token-error-extension-availability-boundary'])results.push({scenario,profile});
  console.log(profile+': six standard token errors, Basic status/challenge, ASCII/no reflection, registered/private extension identifiers and unchanged internal failure passed');
 }finally{await host.close();adapters.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/token-error-taxonomy.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="tinyactors-embedded" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
console.log('Token error taxonomy: '+Math.round(performance.now()-started)+' ms');
