// The issuer's CIMD Service (cimd-service.scxml): provisioning, serving, expiry,
// and its exemption from the MCP redirect restriction. Deterministic processors,
// embedded TinyActors, both issuer profiles.
import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash} from './testing/deterministic-adapters.mjs';
import {config,Scenario,createTestEntropy} from './testing/scenario-config.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/cimd-service.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
// A native app under development, redirecting to its private-use URI scheme: valid OAuth 2.1, refused by the MCP restriction.
const developerRedirect='dev.example.laptop:/callback';
for(const profile of ['oauth21','oidc-dynamic'])for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),entropy=createTestEntropy('cimd-service/'+profile+'/'+engine),checks=[];
 d.cfg={...config(undefined,undefined,profile),mcpRedirectPolicy:true};
 const check=(name,condition)=>{assert.ok(condition,profile+'/'+engine+': '+name);checks.push(name)};
 const scope=profile==='oauth21'?'mcp:read':'openid mcp:read';
 const authorize=client_id=>d.start('authorize',{client_id,redirect_uri:developerRedirect,response_type:'code',scope,state:entropy(),nonce:entropy(),flow:entropy(),browserBinding:entropy(),code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256'}).then(r=>r.response);
 const reachesLogin=r=>isAuthorizationNavigation(r)&&authorizationURL(r).origin==='https://accounts.google.com';
 try{
  const metadata={client_id:'https://attacker.example/chosen',client_name:'Laptop development client',application_type:'native',redirect_uris:[developerRedirect],token_endpoint_auth_method:'none'};
  const provisioned=(await d.start('cimd-service',{operation:'provision',metadata})).response;
  const identifier=provisioned.body.client_id,id=identifier?.slice((d.cfg.issuer+'/cimd/').length);
  check('The service provisions a stable client identifier URL on this issuer, with an expiry',provisioned.status===201&&typeof identifier==='string'&&identifier.startsWith(d.cfg.issuer+'/cimd/')&&provisioned.body.expires_at===a.time+604800);
  check('The service chooses the client identifier, not the developer',identifier!==metadata.client_id&&provisioned.body.document.client_id===identifier);
  const secret=(await d.start('cimd-service',{operation:'provision',metadata:{...metadata,token_endpoint_auth_method:'client_secret_basic'}})).response;
  check('A provisioned document still follows the Client ID Metadata Document rules',secret.status===400&&secret.body.error==='invalid_client_metadata');

  const served=(await d.start('cimd-service',{operation:'serve',id})).response;
  check('A provisioned client identifier resolves to a valid Client ID Metadata Document naming it',served.status===200&&served.body.client_id===identifier&&served.body.client_name===metadata.client_name&&JSON.stringify(served.body.redirect_uris)===JSON.stringify([developerRedirect]));
  const unknown=(await d.start('cimd-service',{operation:'serve',id:'never-provisioned-identifier'})).response;
  check('An identifier the service never provisioned is 404',unknown.status===404);

  const registered=(await d.start('register',{application_type:'native',redirect_uris:[developerRedirect],token_endpoint_auth_method:'none'})).response;
  check('The MCP redirect restriction refuses the redirect for a registered client',registered.status===400&&registered.body.error==='invalid_redirect_uri');
  check('A service-provisioned client with that redirect is authorized',reachesLogin(await authorize(identifier)));
  const fetchedId='https://peer.example/clients/laptop.json';
  a.documents.set(fetchedId,{status:200,body:{...metadata,client_id:fetchedId}});
  const fetched=await authorize(fetchedId);
  check('A fetched document with that redirect stays refused',!reachesLogin(fetched)&&fetched.status===400);

  await h.advance(604801);
  const expired=(await d.start('cimd-service',{operation:'serve',id})).response;
  check('An expired document is 404 and no longer authorizes',expired.status===404&&!reachesLogin(await authorize(identifier)));

  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,profile,checks});console.log(profile+'/'+engine+': '+checks.length+' CIMD Service checks passed');
 }finally{await h.close();a.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/cimd-service.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n');
