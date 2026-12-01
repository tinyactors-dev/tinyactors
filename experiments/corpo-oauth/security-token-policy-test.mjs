import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters,hash,NOW} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {sxmlPath} from './toolchain.mjs';
const source='scenarios/security-token-policy.xml';execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+source,'--method=json','queries/features-json.xq'],{encoding:'utf8'})),fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const[engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'security-tokens/'+profile}),host=new Type(a),d=new Scenario(host,a),checks=[];d.cfg=config(undefined,undefined,profile);
 const check=(name,ok)=>{assert.ok(ok,name);checks.push(name)};
 const start=async(chart,request)=>(await d.start(chart,request)).response;
 const auth=c=>({client_id:c.client_id,...(c.client_secret?{client_secret:c.client_secret,authMethod:c.token_endpoint_auth_method}:{})});
 const record=async(namespace,key)=>(await a.perform('urn:corpo:store','get',{namespace,key},'test-inspect'))[1].value;
 const refresh=(c,token,extra={})=>start('token',{grant_type:'refresh_token',...auth(c),refresh_token:token,...extra});
 async function register(method,extra={}){const r=await start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:method,grant_types:['authorization_code','refresh_token'],...extra});assert.equal(r.status,201);return r.body}
 async function issue(c){
  const verifier=a.random(),request={...auth(c),redirect_uri:c.redirect_uris[0],response_type:'code',scope:profile==='oauth21'?'mcp:read':'openid mcp:read',resource:d.cfg.resource,state:a.random(),nonce:a.random(),code_challenge:hash(verifier),code_challenge_method:'S256',flow:a.random(),browserBinding:a.random(),prompt:'consent'};
  delete request.client_secret;delete request.authMethod;
  const begun=await d.start('authorize',request);assert.equal(begun.response.status,302);const google=authorizationURL(begun.response);
  const code=a.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google});
  const consent=await d.input(begun.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:request.browserBinding});assert.equal(consent.status,200);assert.equal(consent.body.view,'consent');assert.equal(consent.body.scope,request.scope);assert.equal(consent.body.resource,request.resource);
  const accepted=await d.input(begun.actor,'consent.submit',{csrf:consent.body.csrf,approve:true,browserBinding:request.browserBinding});assert.equal(accepted.status,302);
  const tokens=await start('token',{grant_type:'authorization_code',...auth(c),code:authorizationURL(accepted).searchParams.get('code'),redirect_uri:request.redirect_uri,code_verifier:verifier,resource:request.resource});assert.equal(tokens.status,200);assert.equal(typeof tokens.body.refresh_token,'string');
  return{tokens:tokens.body,request};
 }
 try{
  for(const method of ['none','client_secret_basic','client_secret_post']){
   a.time=NOW;const owner=await register(method),other=await register(method),issued=await issue(owner),original=issued.tokens.refresh_token,initial=await record('refresh',hash(original));
   assert.equal(initial.client_id,owner.client_id);assert.equal(initial.scope,issued.request.scope);assert.equal(initial.resource,issued.request.resource);assert.equal(initial.expires,NOW+2592000);
   assert.match(original,/^[A-Za-z0-9_-]{43}$/);assert.equal(Buffer.from(original,'base64url').length,32);
   const alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_',lastIndex=alphabet.indexOf(original.at(-1));assert.equal(lastIndex&3,0);
   const aliases=[1,2,3].map(bits=>original.slice(0,-1)+alphabet[lastIndex|bits]);
   for(const alias of aliases){assert.notEqual(alias,original);assert.deepEqual(Buffer.from(alias,'base64url'),Buffer.from(original,'base64url'),'Alias control must decode to the same bytes');}
   const published=(await a.verifyJWT('corpo',issued.tokens.access_token)).claims;
   const modified=index=>original.slice(0,index)+(original[index]==='A'?'B':'A')+original.slice(index+1);
   const guesses=[modified(0),modified(21),modified(42),...aliases,original+'=',original+String.fromCharCode(0),' '+original,original+' ',original.toUpperCase(),original.toLowerCase(),published.jti,published.sid,issued.tokens.access_token,Buffer.from(JSON.stringify({client_id:owner.client_id,family:initial.family,scope:initial.scope,resource:initial.resource})).toString('base64url'),hash('unauthorized-refresh-guess')];
   for(const forged of new Set(guesses.filter(value=>value!==original))){
    const before=a.effects.length,response=await refresh(owner,forged),effects=a.effects.slice(before);
    assert.equal(response.status,400,'Forged refresh token must fail on its first request');assert.equal(response.body.error,'invalid_grant');assert.equal(response.body.access_token,undefined);assert.equal(response.body.refresh_token,undefined);
    assert.equal(effects.some(effect=>effect.type==='urn:corpo:crypto'&&effect.event==='hash'&&effect.data.value===forged),true,'Lookup must hash the entire unchanged token string');
    assert.equal(effects.some(effect=>effect.type==='urn:corpo:store'&&effect.event==='get'&&effect.data.namespace==='refresh'&&effect.data.key===hash(forged)),true);
    assert.equal(effects.some(effect=>effect.type==='urn:corpo:crypto'&&effect.event==='sign'||effect.type==='urn:corpo:store'&&['insert','put','cas'].includes(effect.event)&&['refresh','families'].includes(effect.data.namespace)),false,'Forged tokens cannot sign credentials or mutate token records');
   }
   assert.equal((await record('refresh',hash(original))).consumed,false);assert.equal((await record('families',initial.family)).revoked,false);
   const wrongOwner=await refresh(other,original);assert.equal(wrongOwner.status,400);assert.equal(wrongOwner.body.error,'invalid_grant');
   const wrongResource=await refresh(owner,original,{resource:'https://other.example/resource'});assert.equal(wrongResource.status,400);assert.equal(wrongResource.body.error,'invalid_target');
   const wrongScope=await refresh(owner,original,{scope:issued.request.scope+' unconsented'});assert.equal(wrongScope.status,400);assert.equal(wrongScope.body.error,'invalid_scope');
   assert.equal((await record('refresh',hash(original))).consumed,false);
   if(method!=='none'){
    const unauth=await refresh(owner,original,{client_secret:'wrong'});assert.equal(unauth.body.error,'invalid_client');assert.equal((await record('refresh',hash(original))).consumed,false);
    const absent=await refresh(owner,original,{client_secret:undefined,authMethod:undefined});assert.equal(absent.body.error,'invalid_client');
   }
   const verified=await a.verifyJWT('corpo',issued.tokens.access_token);assert.equal(verified.valid,true);assert.equal(verified.claims.scope,issued.request.scope);assert.equal(verified.claims.aud,issued.request.resource);assert.equal(verified.claims.iss,d.cfg.issuer);assert.equal(verified.claims.client_id,owner.client_id);assert.equal(verified.claims.sub,initial.subject);assert.match(verified.claims.sub,/^user_/);assert.notEqual(verified.claims.sub,'google-user-123');
   assert.equal((await d.resource(issued.tokens.access_token)).body.result.content[0].text,verified.claims.sub);
   const wrongAudience=a.jwt('corpo',{...verified.claims,aud:'https://other.example/resource'},'at+jwt');assert.equal((await d.resource(wrongAudience)).status,401);
   a.time=NOW+60;const first=await refresh(owner,original);assert.equal(first.status,200);assert.notEqual(first.body.refresh_token,original);assert.equal((await record('refresh',hash(original))).consumed,true);
   const secondRecord=await record('refresh',hash(first.body.refresh_token));assert.equal(secondRecord.expires,initial.expires);assert.equal(secondRecord.scope,initial.scope);assert.equal(secondRecord.resource,initial.resource);assert.equal(secondRecord.family,initial.family);
   a.time=NOW+3599;const second=await refresh(owner,first.body.refresh_token);assert.equal(second.status,200);assert.notEqual(second.body.refresh_token,first.body.refresh_token);assert.equal((await record('refresh',hash(second.body.refresh_token))).expires,initial.expires);
   const replay=await refresh(owner,original);assert.equal(replay.status,400);assert.equal(replay.body.error,'invalid_grant');assert.equal((await record('families',initial.family)).revoked,true);assert.equal((await d.resource(second.body.access_token)).status,401);assert.equal((await refresh(owner,second.body.refresh_token)).body.error,'invalid_grant');
   a.time=NOW;const sessionLimited=await issue(owner),sessionDeadline=(await record('sessions',sessionLimited.request.browserBinding)).expires;
   a.time=sessionDeadline;const sessionExpired=await refresh(owner,sessionLimited.tokens.refresh_token);assert.equal(sessionExpired.status,400);assert.equal(sessionExpired.body.error,'invalid_grant');assert.equal((await record('refresh',hash(sessionLimited.tokens.refresh_token))).consumed,false);
   a.time=NOW;const nativeOwner=await register(method,{application_type:'native',redirect_uris:['http://127.0.0.1/callback']}),lifetime=await issue(nativeOwner),deadline=(await record('refresh',hash(lifetime.tokens.refresh_token))).expires;
   a.time=deadline-1;const last=await refresh(nativeOwner,lifetime.tokens.refresh_token);assert.equal(last.status,200);assert.equal((await record('refresh',hash(last.body.refresh_token))).expires,deadline);
   a.time=deadline;const expired=await refresh(nativeOwner,last.body.refresh_token);assert.equal(expired.status,400);assert.equal(expired.body.error,'invalid_grant');assert.equal((await refresh(nativeOwner,lifetime.tokens.refresh_token)).body.error,'invalid_grant');a.time=NOW;
   const entropyGrant=await issue(owner),entropyDelegate=a.perform.bind(a),entropyMarker=a.effects.length;let entropyFailure=false;
   a.perform=async(type,event,data,session)=>{if(type==='urn:corpo:crypto'&&event==='random'){entropyFailure=true;throw Error('Injected rotation entropy failure');}return entropyDelegate(type,event,data,session)};
   try{
    const failed=await refresh(owner,entropyGrant.tokens.refresh_token);assert.equal(entropyFailure,true);assert.equal(failed.status,503);assert.equal(failed.body.error,d.cfg.issuer+'/errors/temporarily-unavailable');assert.equal(failed.body.access_token,undefined);assert.equal(failed.body.refresh_token,undefined);
   }finally{a.perform=entropyDelegate;}
   assert.equal(a.effects.slice(entropyMarker).some(effect=>effect.type==='urn:corpo:crypto'&&effect.event==='sign'||effect.type==='urn:corpo:store'&&effect.event==='insert'&&effect.data.namespace==='refresh'),false,'Missing rotation entropy cannot fall back to a new refresh token or signing');

  }
  check('Refresh token forgeries and equivalent byte aliases are rejected without consuming the legitimate grant',true);
  check('Rotation entropy failure cannot issue replacement credentials or use a fallback',true);
  check('Refresh grants stay bound to the consented client scope and resource across rotations',true);
  check('Confidential clients authenticate and public clients rotate refresh tokens to detect replay',true);
  check('Every refresh returns a new token and reuse revokes the surviving token family',true);
  check('Refresh grants have a fixed thirty day maximum lifetime and expire at the exact deadline',true);
  check('Browser grants expire with the login session while native grants retain their absolute cutoff',true);
  check('Delayed rotations never extend the original refresh token expiration',true);
  check('Issued access tokens bind audience scope issuer and local resource owner subject',true);
  check('The resource refuses a correctly signed access token for another audience',true);
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared check '+name);
  results.push({engine,profile});console.log(profile+' / '+engine+': '+checks.length+' security token checks across public Basic and POST clients passed');
 }finally{await host.close();a.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during validation');
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');writeFileSync('evidence/security-token-policy.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
