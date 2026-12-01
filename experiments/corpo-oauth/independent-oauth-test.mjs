import {isNavigation,navigationTarget} from './testing/http-navigation.mjs';
import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import {isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import * as oauth from 'oauth4webapi';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {sxmlPath} from './toolchain.mjs';

const source='scenarios/independent-oauth.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+source,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const actorRuntime=process.env.TEST_ACTOR_RUNTIME||'tinyactors',engine=actorRuntime==='xstate'?'xstate':'tinyactors-embedded';
const app=await startServer({port:0,actorRuntime,authorizationProfile:'oauth21'}),results=[];
const unsafe={[oauth.allowInsecureRequests]:true};
let cookie='';
async function browse(url,options={}){
 const r=await fetch(url,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...options.headers}});
 if(r.headers.has('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0];return r;
}
const tokenError=code=>error=>error instanceof oauth.ResponseBodyError&&error.error===code;
try{
 for(const method of ['none','client_secret_basic','client_secret_post']){
  const checks=[],check=(name,value)=>{assert.ok(value,method+' / '+name);checks.push(name)};
  const as=await oauth.processDiscoveryResponse(new URL(app.origin),await oauth.discoveryRequest(new URL(app.origin),{...unsafe,algorithm:'oauth2'}));
  check('Independent RFC8414 discovery identifies the strict OAuth issuer',as.issuer===app.origin&&as.authorization_endpoint===app.origin+'/authorize'&&as.token_endpoint===app.origin+'/token');
  check('Strict metadata advertises mcp scope and S256 without OpenID capabilities',JSON.stringify(as.scopes_supported)==='["mcp:read"]'&&JSON.stringify(as.code_challenge_methods_supported)==='["S256"]'&&as.userinfo_endpoint===undefined&&as.id_token_signing_alg_values_supported===undefined);
  check('Strict issuer does not expose OpenID discovery or UserInfo',(await fetch(app.origin+'/.well-known/openid-configuration')).status===404&&(await fetch(app.origin+'/userinfo')).status===404);
  const metadata={client_name:'Independent strict OAuth '+method,redirect_uris:['https://oauth-client.example/callback'],grant_types:['authorization_code','refresh_token'],response_types:['code'],token_endpoint_auth_method:method};
  const registrationResponse=await fetch(as.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(metadata)});
  assert.equal(registrationResponse.status,201);const registered=await registrationResponse.json();
  const client={client_id:registered.client_id,token_endpoint_auth_method:method};
  const clientAuth=method==='none'?oauth.None():(method==='client_secret_basic'?oauth.ClientSecretBasic:oauth.ClientSecretPost)(registered.client_secret);
  check('Dynamic OAuth registration preserves the selected authentication method',registered.token_endpoint_auth_method===method&&registered.scope==='mcp:read'&&(method==='none'?!Object.hasOwn(registered,'client_secret'):typeof registered.client_secret==='string'));
  const openidRegistration=await fetch(as.registration_endpoint,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({...metadata,scope:'openid mcp:read'})});
  check('Strict registration refuses downstream OpenID scopes',openidRegistration.status===400&&(await openidRegistration.json()).error==='invalid_client_metadata');
  async function grant(){
   const verifier=oauth.generateRandomCodeVerifier(),challenge=await oauth.calculatePKCECodeChallenge(verifier),state=oauth.generateRandomState();
   const parameters=new URLSearchParams({client_id:client.client_id,redirect_uri:metadata.redirect_uris[0],response_type:'code',scope:'mcp:read',resource:app.origin+'/mcp',code_challenge:challenge,code_challenge_method:'S256',state,prompt:'consent'});
   let response=await browse(as.authorization_endpoint+'?'+parameters);
   for(let n=0;isAuthorizationNavigation(response)&&n<3;n++){
    const location=response.headers.get('location');assert.ok(location.startsWith(app.origin+'/'),'only the local Google fixture may be followed');response=await browse(location);
   }
   assert.equal(response.status,200);const html=await response.text();
   const flow=html.match(/name="flow" value="([^"]+)"/)[1],csrf=html.match(/name="csrf" value="([^"]+)"/)[1];
   response=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow,csrf,approve:'yes'})});assert.equal(response.status,302);
   const callback=oauth.validateAuthResponse(as,client,new URL(response.headers.get('location')),state);assert.ok(callback.has('code'));
   return {verifier,callback,parameters};
  }
  const authorization=await grant();
  check('Independent client validates strict code state and issuer binding',authorization.callback.has('code'));
  const openid=new URLSearchParams(authorization.parameters);openid.set('scope','openid mcp:read');
  const refused=await browse(as.authorization_endpoint+'?'+openid);assert.ok(await isNavigation(refused));const refusal=(await navigationTarget(refused));
  check('Strict authorization rejects OpenID scope with bound OAuth error',refusal.searchParams.get('error')==='invalid_scope'&&refusal.searchParams.get('state')===openid.get('state')&&refusal.searchParams.get('iss')===as.issuer);
  const missing=new URLSearchParams(authorization.parameters);missing.delete('code_challenge');missing.delete('code_challenge_method');const noPkce=await browse(as.authorization_endpoint+'?'+missing);
  check('Strict authorization still requires S256 PKCE',await isNavigation(noPkce)&&(await navigationTarget(noPkce)).searchParams.get('error')==='invalid_request');
  const exchange=(grant,verifier=grant.verifier)=>oauth.authorizationCodeGrantRequest(as,client,clientAuth,grant.callback,metadata.redirect_uris[0],verifier,{...unsafe,additionalParameters:{resource:app.origin+'/mcp'}});
  await assert.rejects(oauth.processAuthorizationCodeResponse(as,client,await exchange(authorization,oauth.generateRandomCodeVerifier())),tokenError('invalid_grant'));
  check('Independent exchange rejects a mismatched PKCE verifier',true);
  const tokenResponse=await exchange(authorization),tokens=await oauth.processAuthorizationCodeResponse(as,client,tokenResponse);
  check('Independent strict exchange returns OAuth tokens without an ID token',tokens.token_type==='bearer'&&tokens.scope==='mcp:read'&&typeof tokens.access_token==='string'&&typeof tokens.refresh_token==='string'&&!Object.hasOwn(tokens,'id_token'));
  const claims=await oauth.validateJwtAccessToken(as,new Request(app.origin+'/mcp',{headers:{Authorization:'Bearer '+tokens.access_token}}),app.origin+'/mcp',unsafe);
  check('Independent validator verifies strict access signature audience and client',typeof claims.sub==='string'&&claims.client_id===client.client_id&&claims.scope==='mcp:read');
  const rpc=await fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+tokens.access_token},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}})});
  check('Strict access token authorizes the MCP resource',rpc.status===200&&(await rpc.json()).result.content[0].text===claims.sub);
  const refreshed=await oauth.processRefreshTokenResponse(as,client,await oauth.refreshTokenGrantRequest(as,client,clientAuth,tokens.refresh_token,unsafe));
  check('Independent strict refresh rotates tokens without issuing OpenID data',typeof refreshed.refresh_token==='string'&&refreshed.refresh_token!==tokens.refresh_token&&refreshed.scope==='mcp:read'&&!Object.hasOwn(refreshed,'id_token'));
  await assert.rejects(oauth.processAuthorizationCodeResponse(as,client,await exchange(authorization)),tokenError('invalid_grant'));
  check('Independent client observes authorization code replay rejection',true);
  const denied=await fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+refreshed.access_token},body:JSON.stringify({jsonrpc:'2.0',id:2,method:'ping'})});
  check('Code replay revokes the strict token family',denied.status===401);
  const second=await grant(),fresh=await oauth.processAuthorizationCodeResponse(as,client,await exchange(second));
  await oauth.processRevocationResponse(await oauth.revocationRequest(as,client,clientAuth,fresh.refresh_token,unsafe));
  const revoked=await fetch(app.origin+'/mcp',{method:'POST',headers:{'Content-Type':'application/json',Authorization:'Bearer '+fresh.access_token},body:JSON.stringify({jsonrpc:'2.0',id:3,method:'ping'})});
  check('Independent revocation invalidates strict resource access',revoked.status===401);
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing declared assertion '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({method,checks});console.log(engine+'/'+method+': '+checks.length+' independent strict OAuth checks passed');
 }
 assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Sources changed during independent strict validation');
 const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
 writeFileSync('evidence/independent-oauth-'+actorRuntime+'.xml','<t:results xmlns:t="urn:corpo:tests" profile="oauth21" fingerprint="'+fingerprint+'">'+results.flatMap(result=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" method="'+result.method+'" profile="oauth21" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
}finally{await app.close()}
