import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters as Adapters,hash,NOW,b64} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {sxmlPath} from './toolchain.mjs';
const sxml=sxmlPath();execFileSync(sxml,['validate','--schema','schemas/features.xsd','scenarios/google-interop-compliance.xml']);
const cases=JSON.parse(execFileSync(sxml,['xquery','--context-item=scenarios/google-interop-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const profile of ['oauth21','oidc-dynamic']){
 const random=createTestEntropy('google-interop/'+engine+'/'+profile);
 const adapters=new Adapters({seed:'google-interop/'+profile}),host=new Host(adapters),driver=new Scenario(host,adapters);driver.cfg=config(undefined,undefined,profile);let replyTransform=null,replyStatus=200,replyThrows=false;
 const originalPerform=adapters.perform.bind(adapters);
 adapters.perform=async(type,event,data,session)=>{if(type==='urn:corpo:http'&&event==='http.fetch'&&replyThrows)throw Error('test-only unavailable Google transport');const reply=await originalPerform(type,event,data,session);if(type==='urn:corpo:http'&&event==='http.fetch'&&reply?.[1].status===200){reply[1].status=replyStatus;if(replyTransform)reply[1].body=replyTransform(reply[1].body);}return reply;};
 try{
  const registration=(await driver.start('register',{redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:profile==='oidc-dynamic'?['authorization_code','implicit']:['authorization_code'],response_types:profile==='oidc-dynamic'?['code','id_token','id_token token']:['code']})).response;assert.equal(registration.status,201);const client=registration.body;
  const modes=[['code','query'],['code','form_post'],...(profile==='oidc-dynamic'?[['id_token','fragment'],['id_token','form_post'],['id_token token','fragment'],['id_token token','form_post']]:[])];
  for(const [type,mode] of modes){const checks=[];const check=(name,value)=>{assert.ok(value,engine+'/'+profile+'/'+type+'/'+mode+': '+name);checks.push(name)};
   function responseFields(response){if(response.body?.view==='form_post'||response.body?.view==='authorization_error'){if(response.body.view==='authorization_error')authorizationURL(response);assert.equal(response.body.action,client.redirect_uris[0]);return response.body.fields;}assert.ok(isAuthorizationNavigation(response));const location=authorizationURL(response);assert.equal(location.origin,new URL(client.redirect_uris[0]).origin);assert.equal(location.pathname,'/cb');return Object.fromEntries(mode==='fragment'?new URLSearchParams(location.hash.slice(1)):location.searchParams);}
   async function begin(extra={}){replyTransform=null;replyStatus=200;replyThrows=false;const req={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:type,response_mode:mode,scope:profile==='oidc-dynamic'?'openid mcp:read':'mcp:read',prompt:'consent',...(profile==='oidc-dynamic'?{nonce:random()}:{}),state:'state +/% Õ '+random(),code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',browserBinding:random(),flow:random(),...extra};const start=await driver.start('authorize',req);assert.equal(start.response.status,302);const upstream=authorizationURL(start.response);assert.equal(upstream.origin,'https://accounts.google.com');return {req,start,upstream,beginEffects:adapters.effects.length};}
   async function callback(flow,extra={},claims={},tamper=null){const code=adapters.issueGoogleCode(flow.upstream.searchParams.get('nonce'),claims,flow.upstream.searchParams.get('code_challenge'),{authorization:flow.upstream});if(tamper)adapters.googleCodes.get(code).idToken=tamper(adapters.googleCodes.get(code).idToken);flow.googleId=adapters.googleCodes.get(code).idToken;return driver.input(flow.start.actor,'google.callback',{state:flow.upstream.searchParams.get('state'),browserBinding:flow.req.browserBinding,code,...extra});}
   function rejected(name,flow,response,error='server_error'){const values=responseFields(response);check(name,values.error===error&&values.state===flow.req.state&&values.iss===driver.cfg.issuer&&values.code===undefined&&values.access_token===undefined&&values.id_token===undefined);assert.equal(adapters.effects.slice(flow.beginEffects).some(e=>e.type==='urn:corpo:store'&&e.data.namespace==='identities'),false,'rejected upstream input must not map an account');}
   for(const error of ['access_denied','login_required','interaction_required','account_selection_required','consent_required','temporarily_unavailable','server_error']){const flow=await begin();const response=await driver.input(flow.start.actor,'google.callback',{state:flow.upstream.searchParams.get('state'),browserBinding:flow.req.browserBinding,error,error_description:'Do not forward upstream diagnostics',error_uri:'https://upstream.example/private'});rejected('bound '+error+' returns the downstream error state and issuer',flow,response,error);assert.equal(responseFields(response).error_description,undefined);assert.equal(adapters.effects.slice(flow.beginEffects).some(e=>e.type==='urn:corpo:http'&&e.event==='http.fetch'),false,'error callback must not exchange a code');}
   {const flow=await begin();const response=await driver.input(flow.start.actor,'google.callback',{state:flow.upstream.searchParams.get('state'),browserBinding:flow.req.browserBinding,error:'untrusted-upstream-error'});rejected('unknown upstream errors become server_error without diagnostic forwarding',flow,response);}
   {const flow=await begin();const response=await callback(flow,{error:'access_denied'});rejected('a callback containing both code and error is rejected before exchange',flow,response);assert.equal(adapters.effects.slice(flow.beginEffects).some(e=>e.event==='http.fetch'),false);}
   for(const [name,extra] of [['wrong upstream state',{state:'attacker'}],['wrong browser binding',{browserBinding:'other-browser'}]]){const flow=await begin();const response=await callback(flow,extra);check(name+' remains a local error without downstream redirect',response.status===401&&response.body?.error==='invalid_upstream_identity'&&response.headers.Location===undefined);assert.equal(adapters.effects.slice(flow.beginEffects).some(e=>e.event==='http.fetch'),false);}
   {const flow=await begin();rejected('invalid signed upstream identity returns a bound OAuth error',flow,await callback(flow,{}, {aud:'wrong-google-client'}));}
   for(const [name,transform] of [
    ['missing access_token',body=>{delete body.access_token;return body;}],['empty access_token',body=>({...body,access_token:''})],['nonstring access_token',body=>({...body,access_token:17})],
    ['missing token_type',body=>{delete body.token_type;return body;}],['unsupported token_type',body=>({...body,token_type:'MAC'})],['nonstring token_type',body=>({...body,token_type:17})],
    ['missing id_token',body=>{delete body.id_token;return body;}],['empty id_token',body=>({...body,id_token:''})],['mixed success and error',body=>({...body,error:'access_denied'})],
    ['invalid expires_in',body=>({...body,expires_in:'300'})],['negative expires_in',body=>({...body,expires_in:-1})],['invalid scope',body=>({...body,scope:17})],
    ['null token response',()=>null],['array token response',()=>[]]
   ]){const flow=await begin();replyTransform=transform;rejected(name+' is rejected before account mapping',flow,await callback(flow));}
   {const flow=await begin();replyStatus=201;rejected('non-200 token success status is rejected',flow,await callback(flow));}
   {const flow=await begin();replyThrows=true;rejected('failed Google token transport returns temporarily_unavailable',flow,await callback(flow),'temporarily_unavailable');}
   {const flow=await begin();rejected('legacy Google issuer is rejected unless explicitly configured',flow,await callback(flow,{}, {iss:'accounts.google.com'}));}
   {const flow=await begin();rejected('untrusted additional Google audiences are rejected',flow,await callback(flow,{}, {aud:[driver.cfg.googleClientId,'https://untrusted.example'],azp:driver.cfg.googleClientId}));}
   for(const [label,claims] of [
    ['wrong azp',{azp:'other-client'}],['empty azp',{azp:''}],['nonstring azp',{azp:7}],
    ['missing azp with multiple audience entries',{aud:[driver.cfg.googleClientId,driver.cfg.googleClientId]}]
   ]){const flow=await begin();rejected(label+' is rejected before account mapping',flow,await callback(flow,{},claims));}
   for(const [label,claims] of [
    ['missing exp',{exp:undefined}],['null exp',{exp:null}],['string exp',{exp:String(NOW+300)}],['expiry at current time',{exp:NOW}],['past exp',{exp:NOW-1}],
    ['missing iat',{iat:undefined}],['string iat',{iat:String(NOW)}],['future iat beyond clock skew',{iat:NOW+61}]
   ]){const flow=await begin();rejected(label+' is rejected before account mapping',flow,await callback(flow,{},claims));}
   for(const [label,claims] of [['missing nonce',{nonce:undefined}],['empty nonce',{nonce:''}],['wrong nonce',{nonce:'other'}],['nonstring nonce',{nonce:7}]]){const flow=await begin();rejected(label+' is rejected before account mapping',flow,await callback(flow,{},claims));}
   for(const [label,tamper] of [
    ['corrupt ID-token signature',jwt=>jwt.slice(0,-1)+(jwt.endsWith('A')?'B':'A')],
    ['wrong issuer key',jwt=>adapters.jwt('corpo',JSON.parse(Buffer.from(jwt.split('.')[1],'base64url')))],
    ['unsecured ID token',jwt=>b64(JSON.stringify({alg:'none'}))+'.'+jwt.split('.')[1]+'.'],
    ['unsupported ID-token algorithm',jwt=>b64(JSON.stringify({alg:'HS256'}))+'.'+jwt.split('.')[1]+'.'+jwt.split('.')[2]],
    ['encrypted ID token',()=> 'a.b.c.d.e']
   ]){const flow=await begin();rejected(label+' is rejected before account mapping',flow,await callback(flow,{},{},tamper));}
   async function mappedSubject(claims){
    const flow=await begin();let response=await callback(flow,{},claims);assert.equal(response.body?.view,'consent');
    response=await driver.input(flow.start.actor,'consent.submit',{csrf:response.body.csrf,browserBinding:flow.req.browserBinding,approve:true});
    let issued=responseFields(response);if(type==='code'){const token=(await driver.start('token',{grant_type:'authorization_code',client_id:client.client_id,redirect_uri:client.redirect_uris[0],code:issued.code,code_verifier:'v'.repeat(43)})).response;assert.equal(token.status,200);issued=token.body;}
    const identity=await adapters.verifyJWT('corpo',issued.id_token||issued.access_token);assert.equal(identity.valid,true);return{subject:identity.claims.sub,flow};
   }
   {const accepted=await mappedSubject({azp:driver.cfg.googleClientId});check('matching authorized party on a single audience is accepted',typeof accepted.subject==='string');}
   {const accepted=await mappedSubject({aud:[driver.cfg.googleClientId,driver.cfg.googleClientId],azp:driver.cfg.googleClientId});check('trusted audience array with matching authorized party is accepted',typeof accepted.subject==='string');}
   {const accepted=await mappedSubject({exp:NOW+0.5,iat:NOW});check('future fractional expiry remains valid without truncation',typeof accepted.subject==='string');}
   {const first=await mappedSubject({sub:'identity-stable-sub',email:'before@example.test',name:'First',preferred_username:'before',phone_number:'+1000'}),second=await mappedSubject({sub:'identity-stable-sub',email:'after@example.test',name:'Second',preferred_username:'after',phone_number:'+2000'}),other=await mappedSubject({sub:'identity-other-sub',email:'after@example.test',name:'Second',preferred_username:'after',phone_number:'+2000'});
    check('same provider subject retains its local identity when other claims change',first.subject===second.subject);
    check('different provider subjects sharing personal attributes never merge',other.subject!==second.subject);
    const records=[...adapters.records].filter(([key])=>JSON.parse(key)[0]==='identities');
    check('account mapping stores only issuer and subject identifiers',records.every(([key,record])=>JSON.parse(key)[1]===record.value.issuer+'|'+record.value.upstreamSubject&&Object.keys(record.value).sort().join(' ')==='issuer subject upstreamSubject'));
    const marker=adapters.effects.length;
    await assert.rejects(driver.input(first.flow.start.actor,'google.callback',{state:first.flow.upstream.searchParams.get('state'),browserBinding:first.flow.req.browserBinding,code:'replayed-code'}));
    check('completed callback replay cannot exchange or map a new account',!adapters.effects.slice(marker).some(e=>e.event==='http.fetch'||e.data?.namespace==='identities'));
   }
   {const flow=await begin();replyTransform=body=>({...body,token_type:'bEaReR',scope:'openid email',future_extension:{value:true}});let response=await callback(flow);assert.equal(response.body?.view,'consent');assert.equal(JSON.stringify(response.body).includes(flow.googleId),false);response=await driver.input(flow.start.actor,'consent.submit',{csrf:response.body.csrf,browserBinding:flow.req.browserBinding,approve:true});const values=responseFields(response);let issued=values;if(type==='code'){const token=(await driver.start('token',{grant_type:'authorization_code',client_id:client.client_id,redirect_uri:client.redirect_uris[0],code:values.code,code_verifier:'v'.repeat(43)})).response;assert.equal(token.status,200);issued=token.body;}
    const verified=await adapters.verifyJWT('corpo',profile==='oidc-dynamic'?issued.id_token:issued.access_token);check('valid bearer responses ignore unknown members and preserve downstream-only tokens',verified.valid&&verified.claims.iss===driver.cfg.issuer&&(profile==='oidc-dynamic'?verified.claims.aud===client.client_id&&issued.id_token!==flow.googleId:verified.claims.aud===driver.cfg.resource&&issued.id_token===undefined)&&!JSON.stringify(issued).includes('google-fixture-')&&!JSON.stringify(issued).includes(flow.googleId));}
   for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Unexecuted XML assertion '+name);for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
   results.push({engine,profile,type,mode,checks});console.log(engine+'/'+profile+'/'+type+'/'+mode+': '+checks.length+' Google interop compliance checks passed');
  }
 }finally{await host.close();adapters.close();}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during Google interop validation; rerun');
writeFileSync('evidence/google-interop-compliance.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" response-type="'+esc(r.type)+'" response-mode="'+r.mode+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
