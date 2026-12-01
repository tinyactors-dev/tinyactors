// The client credentials grant (OAuth 2.1 4.2) on the profile that offers it, and
// its absence from one that does not. Deterministic processors, embedded TinyActors.
import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/client-credentials.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),checks=[];
 const check=(name,condition)=>{assert.ok(condition,engine+': '+name);checks.push(name)};
 const complete=config(undefined,undefined,'complete'),strict=config(undefined,undefined,'oauth21');
 const register=async(metadata,cfg=complete)=>{d.cfg=cfg;return(await d.start('register',metadata)).response;};
 const token=async(client,patch={},cfg=complete)=>{d.cfg=cfg;return(await d.start('token',{grant_type:'client_credentials',client_id:client.client_id,authMethod:'client_secret_basic',client_secret:client.client_secret,...patch})).response;};
 try{
  const service=await register({client_name:'Nightly report job',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope:'mcp:read'});
  check('A confidential client registers for client_credentials without redirect URIs or response types',service.status===201&&!service.body.redirect_uris&&JSON.stringify(service.body.response_types)==='[]'&&typeof service.body.client_secret==='string');
  const publicService=await register({grant_types:['client_credentials'],token_endpoint_auth_method:'none'});
  check('A public client cannot register for client_credentials',publicService.status===400&&publicService.body.error==='invalid_client_metadata');

  const issued=await token(service.body);
  const claims=issued.status===200?(await a.verifyJWT('corpo',issued.body.access_token)).claims:{};
  check('An authenticated confidential client gets an access token for itself, with its own scope and no refresh token',issued.status===200&&issued.body.token_type==='Bearer'&&issued.body.scope==='mcp:read'&&!issued.body.refresh_token&&!issued.body.id_token&&claims.sub===service.body.client_id&&claims.client_id===service.body.client_id);
  d.cfg=complete;const resource=(await d.start('resource',{bearer:issued.body.access_token,rpcId:1,method:'tools/call',params:{name:'whoami'}})).response;
  check('The client\'s access token opens the protected resource',resource.status===200);
  const wrong=await token(service.body,{client_secret:'not-the-secret'});
  check('Wrong client credentials are refused with invalid_client',wrong.status===401&&wrong.body.error==='invalid_client');
  const beyond=await token(service.body,{scope:'mcp:read profile'}),user=await token(service.body,{scope:'openid'});
  check('A scope beyond the client\'s, or one that names an end user, is invalid_scope',beyond.status===400&&beyond.body.error==='invalid_scope'&&user.status===400&&user.body.error==='invalid_scope');
  const webApp=await register({redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'client_secret_basic'});assert.equal(webApp.status,201);
  const notRegistered=await token(webApp.body);
  check('A client not registered for the grant is unauthorized_client',notRegistered.status===400&&notRegistered.body.error==='unauthorized_client');
  const strictClient=await register({redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'client_secret_basic'},strict);assert.equal(strictClient.status,201);
  const unsupported=await token(strictClient.body,{},strict);
  check('An issuer whose profile does not offer the grant answers unsupported_grant_type',unsupported.status===400&&unsupported.body.error==='unsupported_grant_type');
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' client credentials checks passed');
 }finally{await h.close();a.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/client-credentials.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n');
