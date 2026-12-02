import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation,signInFirst} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {authorizationProfile} from './profile-config.mjs';
import {DeterministicAdapters,NOW,hash} from './testing/deterministic-adapters.mjs';

// Only actor semantics are exercised here. Production processor mechanics have
// separate integration suites; every external effect below uses test stand-ins.
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const redirect='https://rp.example/callback',results=[];
const ids={registration:'deterministic-registration',scope:'deterministic-scope-rejection',pkce:'deterministic-pkce',code:'deterministic-code-replay',refresh:'deterministic-refresh-replay',nonce:'deterministic-google-nonce',audience:'deterministic-google-audience',googleExpiry:'deterministic-google-expiry',state:'deterministic-google-state',expiry:'deterministic-token-expiry',transcript:'deterministic-transcript',associated:'det-pkce-associated',required:'det-pkce-required',missing:'det-pkce-missing-grant-challenge'};
function cfg(profile){const features=authorizationProfile(profile),issuer='https://corpo.dev';return{profile,features,issuer,resource:issuer+'/mcp',resourceMetadata:issuer+'/.well-known/oauth-protected-resource/mcp',scopes:features.scopes.join(' '),mcpVersion:'2025-11-25',googleClientId:'corpo-google-client.apps.googleusercontent.com',googleAuthorization:'https://accounts.google.com/o/oauth2/v2/auth',googleToken:'https://oauth2.googleapis.com/token',googleCallback:issuer+'/login/google/callback',now:NOW};}
function transcript(effects){const sessions=new Map();return effects.map(e=>{if(!sessions.has(e.session))sessions.set(e.session,sessions.size+1);return{...e,session:String(sessions.get(e.session))};});}
async function run(profile,Type){
 const a=new DeterministicAdapters({seed:'actor-suite/'+profile}),h=new Type(a),config=cfg(profile),checks=[];let serial=0,flow=0;
 const check=(id,name,value)=>{assert.ok(value,profile+': '+name);checks.push({id:ids[id],name});};
 const response=id=>{const found=a.responses.filter(r=>r.requestId===id);assert.equal(found.length,1,'single correlated response '+id);return found[0];};
 const start=async(chart,body)=>{const requestId='request-'+(++serial),actor=await h.spawn(chart,{cfg:config,req:{requestId,...body}});await h.idle();return{actor,response:response(requestId)};};
 const input=async(actor,event,body)=>{const requestId='request-'+(++serial);await h.send(actor,event,{requestId,...body});await h.idle();return response(requestId);};
 const scope=profile==='oauth21'?'mcp:read':'openid mcp:read';let client;
 async function authorization({claims={},badState=false,requestedScope=scope}={}){
  const label='flow-'+(++flow),verifier=hash(label+'/verifier'),nonce=hash(label+'/nonce'),browserBinding=hash(label+'/browser');
  const request={client_id:client.client_id,redirect_uri:redirect,response_type:'code',scope:requestedScope,resource:config.resource,prompt:'consent',state:label+'/state',...(profile==='oidc-dynamic'?{nonce}:{}),code_challenge:hash(verifier),code_challenge_method:'S256',browserBinding,flow:label};
  const first=await start('authorize',request);assert.ok(isAuthorizationNavigation(first.response));
  const google=authorizationURL(first.response);
  if(google.origin!==new URL(config.googleAuthorization).origin)return{response:first.response,verifier,nonce};
  const code=a.issueGoogleCode(google.searchParams.get('nonce'),claims,google.searchParams.get('code_challenge'),{authorization:google});
  const callback=await input(first.actor,'google.callback',{state:badState?'wrong-state':google.searchParams.get('state'),code,browserBinding});
  if(callback.body?.view!=='consent')return{response:callback,verifier,nonce};
  assert.equal(callback.body.view,'consent');
  const accepted=await input(first.actor,'consent.submit',{csrf:callback.body.csrf,approve:true,browserBinding});
  assert.equal(accepted.status,302);const target=authorizationURL(accepted);assert.equal(target.searchParams.get('state'),request.state);
  return{response:accepted,code:target.searchParams.get('code'),verifier,nonce,challenge:request.code_challenge,challengeMethod:request.code_challenge_method};
 }
 const token=(grant,patch={})=>start('token',{grant_type:'authorization_code',client_id:client.client_id,redirect_uri:redirect,resource:config.resource,code:grant.code,code_verifier:grant.verifier,...patch}).then(r=>r.response);
 const refresh=value=>start('token',{grant_type:'refresh_token',client_id:client.client_id,resource:config.resource,refresh_token:value}).then(r=>r.response);
 const resource=value=>start('resource',{bearer:value,rpcId:1,method:'tools/call',params:{name:'whoami'}}).then(r=>r.response);
 const error=(r,name)=>r.status===400&&r.body.error===name;
 const redirectedError=(r,name)=>isAuthorizationNavigation(r)&&authorizationURL(r).searchParams.get('error')===name;
 try{
  const registered=await start('register',{redirect_uris:[redirect],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token'],response_types:['code']});
  client=registered.response.body;check('registration','public client registration succeeds',registered.response.status===201&&typeof client.client_id==='string');
  const unsupported=await authorization({requestedScope:'unsupported'});check('scope','unsupported scope is rejected after sign-in',redirectedError(unsupported.response,'invalid_scope'));
  for(const method of ['none','client_secret_basic']){
   const registeredForMissing=await start('register',{redirect_uris:[redirect],token_endpoint_auth_method:method,grant_types:['authorization_code']});assert.equal(registeredForMissing.response.status,201);
   const deniedRequest={client_id:registeredForMissing.response.body.client_id,redirect_uri:redirect,response_type:'code',scope,resource:config.resource,state:'missing-challenge/'+method,...(profile==='oidc-dynamic'?{nonce:'nonce'}:{}),browserBinding:'browser/'+method,flow:'missing/'+method};
   // Its error goes back to the client after the sign-in (docs/PLAN.md decision 12).
   const denied=await signInFirst({cfg:config,input},a,await start('authorize',deniedRequest),deniedRequest);
   check('required',method+' authorization requires code challenge',redirectedError(denied,'invalid_request')&&authorizationURL(denied).searchParams.get('state')===deniedRequest.state);
  }
  const grant=await authorization();
  const saved=await a.perform('urn:corpo:store','get',{namespace:'codes',key:hash(grant.code)},'inspection');
  check('associated','stored grant binds challenge and method',saved[1].found&&saved[1].value.challenge===grant.challenge&&saved[1].value.challenge_method===grant.challengeMethod);

  check('associated','wrong verifier cannot redeem code',error(await token(grant,{code_verifier:hash('wrong-verifier')}),'invalid_grant'));
  const issued=await token(grant);check('pkce','valid verifier still redeems after wrong attempt',issued.status===200);
  check('pkce','access token reaches resource',(await resource(issued.body.access_token)).status===200);
  check('pkce','profile controls ID token issuance',profile==='oidc-dynamic'?typeof issued.body.id_token==='string':!Object.hasOwn(issued.body,'id_token'));
  if(profile==='oidc-dynamic'){const identity=await a.verifyJWT('corpo',issued.body.id_token);check('pkce','ID token binds client and downstream nonce',identity.valid&&identity.claims.aud===client.client_id&&identity.claims.nonce===grant.nonce);}
  check('code','authorization code replay is rejected',error(await token(grant),'invalid_grant'));
  const legacy=await authorization();
  const legacyRecord=(await a.perform('urn:corpo:store','get',{namespace:'codes',key:hash(legacy.code)},'inspection'))[1].value;
  delete legacyRecord.challenge;delete legacyRecord.challenge_method;
  await a.perform('urn:corpo:store','put',{namespace:'codes',key:hash(legacy.code),value:legacyRecord},'inspection');
  check('missing','stored grant without challenge cannot issue tokens',error(await token(legacy),'invalid_grant'));
  const refreshGrant=await authorization(),first=await token(refreshGrant),next=await refresh(first.body.refresh_token);
  check('refresh','refresh rotates token',next.status===200&&next.body.refresh_token!==first.body.refresh_token);
  check('refresh','refresh reuse is rejected',error(await refresh(first.body.refresh_token),'invalid_grant'));
  check('refresh','refresh reuse revokes newest access token',(await resource(next.body.access_token)).status===401);
  check('refresh','refresh reuse revokes newest refresh token',error(await refresh(next.body.refresh_token),'invalid_grant'));
  check('nonce','wrong Google nonce fails closed',redirectedError((await authorization({claims:{nonce:'wrong'}})).response,'server_error'));
  check('audience','wrong Google audience fails closed',redirectedError((await authorization({claims:{aud:'wrong'}})).response,'server_error'));
  check('googleExpiry','expired Google token fails closed',redirectedError((await authorization({claims:{exp:NOW-1}})).response,'server_error'));
  check('state','wrong upstream state is rejected',(await authorization({badState:true})).response.status===401);
  const expiringGrant=await authorization(),expiringToken=await token(expiringGrant);assert.equal(expiringToken.status,200);a.time=NOW+301;
  check('expiry','logical time expires access token',(await resource(expiringToken.body.access_token)).status===401);a.time=NOW;
  const expiringCode=await authorization();a.time=NOW+121;
  check('expiry','logical time expires authorization code',error(await token(expiringCode),'invalid_grant'));
  return{checks,effects:transcript(a.effects)};
 }finally{await h.close();a.close();}
}
const started=performance.now();
const engines=(process.argv.includes('--all-runtimes')||process.env.DETERMINISTIC_ACTOR_ALL_RUNTIMES==='1')?actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]):actorRuntimes([['tinyactors-embedded',EmbeddedHost]]);
for(const [engine,Type] of engines)for(const profile of ['oauth21','oidc-dynamic']){
 const first=await run(profile,Type),second=await run(profile,Type);
 assert.deepEqual(second,first,profile+': repeated input has identical effect payloads and results (actor handles canonicalized by first appearance)');
 first.checks.push({id:ids.transcript,name:'repeated inputs have byte-identical effect payloads and canonical actor handles'});
 for(const id of new Set(first.checks.map(c=>c.id)))results.push({engine,profile,id,checks:first.checks.filter(c=>c.id===id)});
 console.log(engine+' / '+profile+': '+first.checks.length+' deterministic actor assertions; '+first.effects.length+' identical effects per replay');
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/deterministic-actors.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+r.checks.length+'">'+r.checks.map(c=>'<t:check>'+esc(c.name)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>');
console.log('Deterministic actor suites: '+Math.round(performance.now()-started)+' ms');
