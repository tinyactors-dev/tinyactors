import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation,authorizeAfterSignIn,signInFirst} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash,NOW} from './testing/deterministic-adapters.mjs';
import {hash as productionHash} from './adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';
import {sxmlPath} from './toolchain.mjs';
const source='scenarios/pkce-policy.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+source,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const[engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),checks=[];d.cfg=config(undefined,undefined,profile);
 const check=(name,value)=>{assert.ok(value,profile+'/'+engine+': '+name);checks.push(name)};
 const start=async(chart,request)=>(await d.start(chart,request)).response;
 const auth=c=>({client_id:c.client_id,...(c.client_secret?{authMethod:c.token_endpoint_auth_method,client_secret:c.client_secret}:{})});
 const error=(r,e)=>r.status===400&&r.body.error===e;
 let serial=0;
 const scope=profile==='oauth21'?'mcp:read':'openid mcp:read';
 const req=(c,v,patch={})=>({client_id:c.client_id,redirect_uri:c.redirect_uris[0],response_type:'code',scope,code_challenge:hash(v),code_challenge_method:'S256',prompt:'consent',state:'state-'+(++serial),nonce:'nonce-'+serial,browserBinding:'browser-'+serial,flow:'flow-'+serial,...patch});
 async function begin(c,v,patch={}){const request=req(c,v,patch);const first=await d.start('authorize',request);return{request,first,google:authorizationURL(first.response)}}
 async function authorize(c,v){const f=await begin(c,v);const code=a.issueGoogleCode(f.google.searchParams.get('nonce'),{},f.google.searchParams.get('code_challenge'),{authorization:f.google});let r=await d.input(f.first.actor,'google.callback',{state:f.google.searchParams.get('state'),code,browserBinding:f.request.browserBinding});assert.equal(r.body.view,'consent');r=await d.input(f.first.actor,'consent.submit',{csrf:r.body.csrf,approve:true,browserBinding:f.request.browserBinding});return{...f,code:authorizationURL(r).searchParams.get('code'),response:r}}
 const token=(c,g,v,patch={})=>start('token',{...auth(c),grant_type:'authorization_code',code:g.code,code_verifier:v,redirect_uri:c.redirect_uris[0],...patch});
 try{
  const c=(await start('register',{redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none'})).body;
  const confidential=(await start('register',{redirect_uris:['https://rp.example/cb']})).body;
  const vector='dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk',expected='E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM';
  check('Actual SHA256 processor helper matches RFC7636 Appendix B',productionHash(vector)===expected&&hash(vector)===expected);
  for(const client of [c,confidential])for(const [label,patch]of [['missing',{code_challenge:undefined}],['empty',{code_challenge:''}],['short',{code_challenge:'a'.repeat(42)}],['long',{code_challenge:'a'.repeat(44)}],['illegal alphabet',{code_challenge:'+'.repeat(43)}],['array type',{code_challenge:['a'.repeat(43)]}],['missing method',{code_challenge_method:undefined}],['plain method',{code_challenge_method:'plain'}],['lowercase method',{code_challenge_method:'s256'}]]){
   // Its error goes back to the client after the sign-in (docs/PLAN.md decision 12).
   const r=await authorizeAfterSignIn(d,a,req(client,vector,patch));check((client===c?'Public':'Confidential')+' invalid '+label+' challenge is rejected',isAuthorizationNavigation(r)&&authorizationURL(r).searchParams.get('error')==='invalid_request');
  }
  const linebreaks=[['LF','\n'],['CR','\r'],['CRLF','\r\n'],['U2028','\u2028'],['U2029','\u2029']];
  for(const [label,suffix] of [...linebreaks,['maximum LF','\n']]){
   const verifier='a'.repeat(label==='maximum LF'?128:43)+suffix,grant=await authorize(c,verifier);
   // Redeem exactly once: a second redemption could conceal an illegal first success.
   const response=await token(c,grant,verifier);
   check('Verifier ending with '+label+' is rejected on its first redemption',(error(response,'invalid_request')||error(response,'invalid_grant'))&&response.body.access_token===undefined);
  }
  for(const client of [c,confidential])for(const [label,suffix] of linebreaks){
   // The error goes back to the client after the sign-in (docs/PLAN.md decision
   // 12); the malformed challenge never reaches the upstream login.
   const request=req(client,vector,{code_challenge:hash(vector)+suffix}),started=await d.start('authorize',request),upstream=String(started.response.headers.Location||'');
   const response=await signInFirst(d,a,started,request);
   const target=authorizationURL(response);
   check((client===c?'Public':'Confidential')+' challenge ending with '+label+' is rejected after sign-in and never passed upstream',upstream.startsWith(d.cfg.googleAuthorization)&&!upstream.includes(encodeURIComponent(request.code_challenge))&&!upstream.includes(request.code_challenge)&&isAuthorizationNavigation(response)&&target.origin==='https://rp.example'&&target.searchParams.get('error')==='invalid_request');
  }
  for(const verifier of ['a'.repeat(43),'a'.repeat(128),'A0-._~'.repeat(8)]){const g=await authorize(c,verifier);check('Valid verifier length '+verifier.length+' is accepted',(await token(c,g,verifier)).status===200)}
  const g=await authorize(c,vector),stored=(await a.perform('urn:corpo:store','get',{namespace:'codes',key:hash(g.code)},'inspect'))[1].value;
  check('Code stores challenge method client and redirect bindings',stored.challenge===expected&&stored.challenge_method==='S256'&&stored.client_id===c.client_id&&stored.redirect_uri===c.redirect_uris[0]);
  check('Authorization response contains an opaque code without verifier or challenge',g.code!==vector&&g.code!==expected&&!g.response.headers.Location.includes(vector)&&!g.response.headers.Location.includes(expected));
  for(const[label,v]of [['missing',undefined],['empty',''],['short','a'.repeat(42)],['long','a'.repeat(129)],['space','a'.repeat(42)+' '],['plus','a'.repeat(42)+'+'],['slash','a'.repeat(42)+'/'],['unicode','a'.repeat(42)+'é'],['array',[vector]],['number',7],['null',null]]){const response=await token(c,g,v);check('Invalid '+label+' verifier is rejected',error(response,'invalid_request')||error(response,'invalid_grant'));}
  check('Wrong verifier is rejected without consuming code',error(await token(c,g,'w'.repeat(43)),'invalid_grant'));
  check('Wrong client is rejected without consuming code',error(await token(confidential,g,vector),'invalid_grant'));
  check('Wrong redirect is rejected without consuming code',error(await token(c,g,vector,{redirect_uri:'https://rp.example/other'}),'invalid_grant'));
  check('Original bound verifier still redeems the code',(await token(c,g,vector)).status===200);
  check('Redeemed code cannot be replayed',error(await token(c,g,vector),'invalid_grant'));
  const expires=await authorize(c,vector);a.time=NOW+120;check('Code expires at exact two-minute deadline',error(await token(c,expires,vector),'invalid_grant'));a.time=NOW;
  const legacy=await authorize(c,vector),record=(await a.perform('urn:corpo:store','get',{namespace:'codes',key:hash(legacy.code)},'inspect'))[1].value;delete record.challenge;delete record.challenge_method;await a.perform('urn:corpo:store','put',{namespace:'codes',key:hash(legacy.code),value:record},'fixture');check('Stored code without PKCE cannot use a legacy fallback',error(await token(c,legacy,vector),'invalid_grant'));
  const upstream=await begin(c,vector);check('Upstream RP always requests S256',upstream.google.searchParams.get('code_challenge_method')==='S256');check('Upstream authorization request never exposes the verifier',!upstream.google.searchParams.has('code_verifier'));
  const before=a.effects.length;await d.input(upstream.first.actor,'google.callback',{state:upstream.google.searchParams.get('state'),browserBinding:upstream.request.browserBinding,error:'invalid_request'});check('Upstream S256 failure never retries as plain',!a.effects.slice(before).some(e=>e.event==='http.fetch'||e.event==='http.response'&&e.data.headers?.Location?.startsWith(d.cfg.googleAuthorization)));
  const bound=await begin(c,vector);check('New upstream transaction refreshes state nonce and challenge after an error',bound.google.searchParams.get('state')!==upstream.google.searchParams.get('state')&&bound.google.searchParams.get('nonce')!==upstream.google.searchParams.get('nonce')&&bound.google.searchParams.get('code_challenge')!==upstream.google.searchParams.get('code_challenge'));const upCode=a.issueGoogleCode(bound.google.searchParams.get('nonce'),{},bound.google.searchParams.get('code_challenge'),{authorization:bound.google});const marker=a.effects.length;await d.input(bound.first.actor,'google.callback',{state:bound.google.searchParams.get('state'),code:upCode,browserBinding:bound.request.browserBinding});const sent=a.effects.slice(marker).find(e=>e.event==='http.fetch');check('Upstream RP supplies matching verifier on code exchange',typeof sent.data.form.code_verifier==='string'&&productionHash(sent.data.form.code_verifier)===bound.google.searchParams.get('code_challenge'));
  for(const x of cases)for(const name of x.checks)assert.ok(checks.includes(name),'Missing XML assertion '+name);for(const name of checks)assert.ok(cases.some(x=>x.checks.includes(name)),'Undeclared '+name);
  results.push({engine,profile});console.log(profile+'/'+engine+': '+checks.length+' PKCE policy assertions passed');
 }finally{await h.close();a.close()}
}
const esc=x=>String(x).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/pkce-policy.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>');
