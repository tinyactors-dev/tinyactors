import {providerMetadata} from './gateway.mjs';
import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync,writeFileSync} from 'node:fs';
import vm from 'node:vm';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash} from './testing/deterministic-adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';
import {sxmlPath} from './toolchain.mjs';

execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd','scenarios/authorization-response.xml']);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/authorization-response.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
// The canonical metadata producer, as the gateway exports it.
const metadata=providerMetadata;
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const[engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'authorization-response/'+profile}),h=new Type(a),d=new Scenario(h,a);d.cfg=config(undefined,undefined,profile);
 const checks=[],scope=profile==='oauth21'?'mcp:read':'openid mcp:read',redirect='https://rp.example/callback?existing=a%26b',state='state +&=%?#/ ü 日本語 😀';let serial=0,client;
 const check=(id,name,value)=>{assert.ok(value,profile+' / '+engine+': '+name);checks.push({id,name})};
 const parse=r=>(r.body?.view==='form_post'||r.body?.view==='authorization_error'&&r.body.mode==='form_post')?{fields:new URLSearchParams(r.body.fields),mode:'form_post',action:r.body.action}:{fields:new URLSearchParams(authorizationURL(r).hash?authorizationURL(r).hash.slice(1):authorizationURL(r).search),mode:authorizationURL(r).hash?'fragment':'query',action:r.headers.Location};
 async function flow({mode,type='code',stateValue=state,deny=false,patch={},omitState=false}={}){
  const n='flow-'+(++serial),verifier=hash(n+'/verifier'),browserBinding=hash(n+'/browser');
  const req={client_id:client.client_id,redirect_uri:redirect,response_type:type,scope,prompt:'consent',code_challenge:hash(verifier),code_challenge_method:'S256',state:stateValue,...(profile==='oidc-dynamic'?{nonce:hash(n+'/nonce')}:{}),browserBinding,flow:n,...(mode?{response_mode:mode}:{}),...patch};
  if(omitState)delete req.state;
  const first=await d.start('authorize',req);
  if(first.response.status!==302||!first.response.headers.Location?.startsWith(d.cfg.googleAuthorization))return{response:first.response,verifier,req};
  const upstream=authorizationURL(first.response),code=a.issueGoogleCode(upstream.searchParams.get('nonce'),{},upstream.searchParams.get('code_challenge'),{authorization:upstream});
  const consent=await d.input(first.actor,'google.callback',{state:upstream.searchParams.get('state'),code,browserBinding});
  // An erroneous request's error comes back to the client after the sign-in
  // (docs/PLAN.md decision 12), instead of the consent page.
  if(consent.status===302&&consent.headers.Location?.startsWith(redirect.split('?')[0])||consent.body?.view==='form_post'&&consent.body.action===redirect)return{response:consent,verifier,req};
  assert.equal(consent.body.view,'consent');
  const response=await d.input(first.actor,'consent.submit',{csrf:consent.body.csrf,approve:!deny,browserBinding});
  return{response,verifier,req};
 }
 const redeem=(grant,patch={})=>d.start('token',{grant_type:'authorization_code',client_id:client.client_id,client_secret:client.client_secret,authMethod:'client_secret_basic',code:parse(grant.response).fields.get('code'),code_verifier:grant.verifier,redirect_uri:redirect,...patch}).then(x=>x.response);
 try{
  const registered=await d.start('register',{redirect_uris:[redirect],token_endpoint_auth_method:'client_secret_basic',grant_types:profile==='oidc-dynamic'?['authorization_code','refresh_token','implicit']:['authorization_code','refresh_token'],response_types:profile==='oidc-dynamic'?['code','id_token','id_token token']:['code']});assert.equal(registered.response.status,201);client=registered.response.body;d.cfg.introspectionClientIds=[client.client_id];
  const meta=metadata(d.cfg);
  check('response-metadata','Canonical metadata exposes the issuer identifier',meta.issuer===d.cfg.issuer);
  check('response-metadata','Canonical metadata advertises authorization response issuer support',meta.authorization_response_iss_parameter_supported===true);
  for(const mode of ['query','form_post'])for(const deny of [false,true]){
   const grant=await flow({mode,deny}),r=grant.response,p=parse(r),suffix=mode+' '+(deny?'error':'success');
   check('response-issuer',suffix+' contains exactly one issuer equal to metadata',p.fields.getAll('iss').length===1&&p.fields.get('iss')===meta.issuer);
   check('response-state',suffix+' preserves exact special-character state',p.fields.getAll('state').length===1&&p.fields.get('state')===state);
   check('response-parameters',suffix+' selects the requested response mode',p.mode===mode&&(mode!=='form_post'||p.action===redirect));
   check('response-parameters',suffix+' includes only the corresponding code or error',(deny?p.fields.get('error')==='access_denied'&&!p.fields.has('code'):!!p.fields.get('code')&&!p.fields.has('error'))&&(profile!=='oauth21'||['access_token','refresh_token','id_token'].every(name=>!p.fields.has(name))));
   check('response-no-pkce-leak',suffix+' does not disclose PKCE challenge parameters',!p.fields.has('code_challenge')&&!p.fields.has('code_challenge_method')&&!r.headers.Location?.includes(grant.req.code_challenge)&&!Object.values(r.body?.fields||{}).includes(grant.req.code_challenge));
   if(mode==='query')check('response-query','query '+(deny?'error':'success')+' preserves existing registered query',authorizationURL(r).searchParams.get('existing')==='a&b'&&!authorizationURL(r).hash);
  }
  for(const empty of [true,false]){
   const value=await flow({stateValue:'',omitState:!empty}),p=parse(value.response);
   check('response-state',empty?'An explicitly empty state is returned':'An omitted state is not invented',empty?p.fields.has('state')&&p.fields.get('state')==='':!p.fields.has('state'));
  }
  for(const mode of ['query','form_post']){
   const invalid=await flow({mode,patch:{code_challenge_method:'unsupported'}}),p=parse(invalid.response);
   check('response-pkce-error',mode+' unsupported PKCE method returns invalid_request',p.fields.get('error')==='invalid_request');
   check('response-pkce-error',mode+' unsupported PKCE error explains the requirement',/S256 PKCE/.test(p.fields.get('error_description')||''));
   check('response-issuer',mode+' validation error includes the issuer',p.fields.get('iss')===meta.issuer);
  }
  const invalidRedirect=await flow({mode:'form_post',patch:{redirect_uri:'https://attacker.example/callback'}});
  check('response-invalid-redirect','Unregistered redirect returns a local error with no Location or form action',invalidRedirect.response.status===400&&!invalidRedirect.response.headers.Location&&!invalidRedirect.response.body.action);
  for(const resource of ['',null,false,42,'relative','https://other.example/api',d.cfg.resource+'#fragment',d.cfg.resource+'?query=1']){
   const invalid=await flow({patch:{resource}}),p=parse(invalid.response);
   check('response-resource-validation','Invalid or unsupported resource '+JSON.stringify(resource)+' returns invalid_target',p.fields.get('error')==='invalid_target');
  }
  for(const explicit of [false,true]){
   const grant=await flow({patch:explicit?{resource:d.cfg.resource}:{}}),record=(await a.perform('urn:corpo:store','get',{namespace:'codes',key:hash(parse(grant.response).fields.get('code'))},'inspection'))[1];
   check('response-resource-binding',(explicit?'Explicit':'Default')+' resource is bound to the code grant',record.found&&record.value.resource===d.cfg.resource);
   const mismatch=await redeem(grant,{resource:'https://other.example/api'});check('response-resource-binding',(explicit?'Explicit':'Default')+' grant cannot be redeemed for another resource',mismatch.status===400&&mismatch.body.error==='invalid_target');
   const token=await redeem(grant,explicit?{resource:d.cfg.resource}:{});assert.equal(token.status,200);const verified=await a.verifyJWT('corpo',token.body.access_token);
   check('response-resource-audience',(explicit?'Explicit':'Default')+' access token is restricted to the intended audience',verified.valid&&verified.claims.aud===d.cfg.resource);
   const introspected=(await d.start('introspect',{client_id:client.client_id,client_secret:client.client_secret,authMethod:'client_secret_basic',token:token.body.access_token})).response;
   check('response-resource-audience',(explicit?'Explicit':'Default')+' introspection exposes the same intended audience',introspected.status===200&&introspected.body.active===true&&introspected.body.aud===d.cfg.resource);
  }
  if(profile==='oidc-dynamic'){
   const fragmented=await flow({mode:'fragment'}),p=parse(fragmented.response);
   check('response-fragment','Explicit fragment mode preserves exact state and issuer',p.mode==='fragment'&&p.fields.get('state')===state&&p.fields.get('iss')===meta.issuer);
   for(const type of ['id_token','id_token token']){
    const grant=await flow({type}),p=parse(grant.response),identity=await a.verifyJWT('corpo',p.fields.get('id_token'));
    check('response-implicit-issuer',type+' defaults to fragment with exact state',p.mode==='fragment'&&p.fields.get('state')===state);
    check('response-implicit-issuer',type+' front-channel issuer equals ID token issuer',identity.valid&&identity.claims.iss===p.fields.get('iss')&&p.fields.get('iss')===meta.issuer);
   }
  }
  const applicable=cases.filter(c=>profile==='oidc-dynamic'||!['response-fragment','response-implicit-issuer'].includes(c.id));
  for(const c of applicable)for(const name of c.checks)assert.ok(checks.some(k=>k.id===c.id&&k.name===name),'Missing declared response assertion '+name);
  for(const c of checks)assert.ok(applicable.some(k=>k.id===c.id&&k.checks.includes(c.name)),'Undeclared response assertion '+c.name);
  results.push({engine,profile,cases:applicable,checks});console.log(profile+' / '+engine+': '+checks.length+' deterministic authorization response assertions passed');
 }finally{await h.close();a.close()}
}
const esc=v=>String(v).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/authorization-response.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'" profile="shared">'+results.flatMap(r=>r.cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>');
