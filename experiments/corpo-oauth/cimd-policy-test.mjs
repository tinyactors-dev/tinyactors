import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import{execFileSync}from'node:child_process';import{writeFileSync}from'node:fs';import{createPublicKey}from'node:crypto';
import{CLIHost,EmbeddedHost}from'./hosts.mjs';import{XStateHost}from'./xstate-runtime.mjs';
import{DeterministicAdapters as Adapters,hash,NOW}from'./testing/deterministic-adapters.mjs';import{unsafeFixtureKeys}from'./testing/unsafe-fixture-keys.mjs';import{config,Scenario}from'./testing/scenario-config.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const jwk=createPublicKey(unsafeFixtureKeys.corpo).export({format:'jwk'});
for(const profile of ['oauth21','oidc-dynamic'])for(const [engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new Adapters({seed:'cimd/'+profile+'/'+engine}),h=new Type(a),d=new Scenario(h,a);d.cfg=config(undefined,undefined,profile);let serial=0;const checks=[];
 const check=(id,name,value)=>{assert.ok(value,profile+'/'+engine+': '+name);checks.push({id,name});};
 const metadata=(url,patch={})=>({client_id:url,client_name:'Fixture URL Client',redirect_uris:['https://rp.example/cb'],...patch});
 const request=(url,patch={})=>({client_id:url,redirect_uri:'https://rp.example/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',state:'state-'+(++serial),browserBinding:'browser-'+serial,flow:'flow-'+serial,...patch});
 const document=(url,body,status=200)=>a.documents.set(url,{status,body});
 const authorize=async(url,patch={})=>d.start('authorize',request(url,patch));
 const initialOK=r=>isAuthorizationNavigation(r.response)&&r.response.headers.Location.startsWith(d.cfg.googleAuthorization);
 const failed=r=>r.response.status===400&&!r.response.headers.Location;
 async function candidate(id,patch={},status=200){const url='https://client.example/'+id;document(url,metadata(url,patch),status);return{url,...await authorize(url)};}
 try{
  for(const url of ['http://client.example/meta','https://user@client.example/meta','https://client.example/meta?query=1','https://client.example/meta#fragment','https://client.example/','https://client.example/a/../meta']){const before=a.effects.length;check('cimd-url-policy','reject identifier '+url,failed(await authorize(url))&&!a.effects.slice(before).some(e=>e.event==='http.document'));}
  const port='https://client.example:8443/meta';document(port,metadata(port));check('cimd-url-policy','explicit port allowed',initialOK(await authorize(port)));
  const exact='https://client.example:443/meta';document(exact,metadata('https://client.example/meta'));check('cimd-exact-identity','default port is not normalized',failed(await authorize(exact)));
  document(exact,metadata(exact));check('cimd-exact-identity','exact textual identifier accepted',initialOK(await authorize(exact)));
  for(const value of ['https://CLIENT.example/meta','https://client.example/%6deta','https://client.example/meta/']){document(exact,metadata(value));check('cimd-exact-identity','mismatched identifier rejected '+value,failed(await authorize(exact)));}
  const base=await candidate('default-none');check('cimd-auth-default','omitted authentication resolves public none',initialOK(base));
  check('cimd-auth-default','legacy singular none is accepted',initialOK(await candidate('singular-none',{token_endpoint_auth_method:'none'})));
  const codeReq={grant_type:'authorization_code',client_id:base.url,code:'unknown-code',code_verifier:'v'.repeat(43)};
  const unauth=(await d.start('token',codeReq)).response;check('cimd-auth-default','default none reaches grant validation',unauth.status===400&&unauth.body.error==='invalid_grant');
  const auth=(await d.start('token',{...codeReq,authMethod:'client_secret_basic',client_secret:'wrong'})).response;check('cimd-auth-default','public client rejects supplied authentication',auth.body.error==='invalid_client');
  for(const method of ['client_secret_basic','client_secret_post','client_secret_jwt'])check('cimd-auth-secrets','shared secret method rejected '+method,failed(await candidate('secret-'+method,{token_endpoint_auth_method:method})));
  check('cimd-auth-choices','plural none with unsupported asymmetric choice is accepted',initialOK(await candidate('plural-mixed',{token_endpoint_auth_methods_supported:['private_key_jwt','none']})));
  check('cimd-auth-choices','singular membership required',failed(await candidate('plural-mismatch',{token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_methods_supported:['none']})));
  const unsupported=await candidate('plural-unsupported',{token_endpoint_auth_methods_supported:['private_key_jwt']});check('cimd-auth-choices','only unsupported method rejects with invalid_client',failed(unsupported)&&unsupported.response.body.error==='invalid_client');
  const unsupportedToken=(await d.start('token',{...codeReq,client_id:unsupported.url})).response;check('cimd-auth-choices','unsupported choices reject token request with invalid_client',unsupportedToken.body.error==='invalid_client');
  for(const methods of [[],['none',3],['none','client_secret_basic'],'none'])check('cimd-auth-choices','invalid or secret plural declaration rejects '+JSON.stringify(methods),failed(await candidate('plural-invalid-'+serial,{token_endpoint_auth_methods_supported:methods})));
  check('cimd-auth-choices','compatible singular and plural declarations accepted',initialOK(await candidate('plural-valid',{token_endpoint_auth_method:'none',token_endpoint_auth_methods_supported:['none']})));
  for(const field of ['d','p','q','dp','dq','qi','oth','k'])check('cimd-public-keys','private key member rejected '+field,failed(await candidate('private-'+field,{jwks:{keys:[{...jwk,[field]:'secret'}]}})));
  check('cimd-public-keys','both JWKS forms rejected',failed(await candidate('both-jwks',{jwks:{keys:[jwk]},jwks_uri:'https://client.example/keys'})));
  check('cimd-public-keys','public JWK accepted',initialOK(await candidate('public-jwk',{jwks:{keys:[jwk]}})));
  check('cimd-information-uri','informational URI can have unrelated origin',initialOK(await candidate('information',{client_uri:'https://independent.example/about'})));
  check('cimd-grant-intersection','supported grant and response intersection accepted',initialOK(await candidate('grant-mixed',{grant_types:['authorization_code','unsupported_grant'],response_types:['code','unsupported_response']})));
  check('cimd-grant-intersection','empty grant intersection rejected',failed(await candidate('grant-empty',{grant_types:['unsupported_grant'],response_types:['code']})));
  check('cimd-grant-intersection','empty response intersection rejected',failed(await candidate('response-empty',{grant_types:['authorization_code'],response_types:['unsupported_response']})));
  check('cimd-grant-intersection','no compatible grant response pair rejected',failed(await candidate('pair-empty',{grant_types:['refresh_token'],response_types:['code']})));
  check('cimd-grant-intersection','invalid typed grants rejected',failed(await candidate('grant-type',{grant_types:['authorization_code',3],response_types:['code']})));
  for(const status of [201,204,301,302,400,404,500,503])check('cimd-fetch-errors','non-200 document '+status+' aborts locally',failed(await candidate('status-'+status,{},status)));
  const invalid='https://client.example/invalid';document(invalid,{client_id:'https://other.example/id',client_name:'Wrong',redirect_uris:['https://rp.example/cb']});const invalidResponse=await authorize(invalid);check('cimd-fetch-errors','invalid document never redirects and reports invalid_client',failed(invalidResponse)&&invalidResponse.response.body.error==='invalid_client');
  check('cimd-fetch-errors','token endpoint reports invalid document',(await d.start('token',{...codeReq,client_id:invalid})).response.body.error==='invalid_client');
  const fetched=await candidate('redirect-match');check('cimd-auto-fetch','URL identifier triggers exact HTTP document effect',a.effects.some(e=>e.event==='http.document'&&e.data.url===fetched.url));
  const badRedirect=await authorize(fetched.url,{redirect_uri:'https://rp.example/cb/'});check('cimd-redirect-match','redirect mismatch remains local',badRedirect.response.status===400&&!badRedirect.response.headers.Location);
  // Complete a separate flow with an explicit known browser binding.
  const flow=await authorize(fetched.url,{browserBinding:'known-browser'}),upstream=authorizationURL(flow.response),upCode=a.issueGoogleCode(upstream.searchParams.get('nonce'),{},upstream.searchParams.get('code_challenge'),{authorization:upstream});
  const view=await d.input(flow.actor,'google.callback',{state:upstream.searchParams.get('state'),code:upCode,browserBinding:'known-browser'});assert.equal(view.body.view,'consent');
  const accepted=await d.input(flow.actor,'consent.submit',{csrf:view.body.csrf,approve:true,browserBinding:'known-browser'});check('cimd-issuer-response','successful URL client response includes exact issuer',isAuthorizationNavigation(accepted)&&authorizationURL(accepted).searchParams.get('iss')===d.cfg.issuer);
  const dcr=(await d.start('register',{redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none'})).response;check('cimd-generated-id','server generated IDs do not use HTTPS namespace',dcr.status===201&&!dcr.body.client_id.startsWith('https://'));
  const dcrMixed=(await d.start('register',{redirect_uris:['https://rp.example/cb'],grant_types:['authorization_code','unsupported_grant'],response_types:['code'],token_endpoint_auth_method:'none'})).response;check('cimd-grant-intersection','DCR still rejects unsupported grant instead of filtering',dcrMixed.status===400);
  results.push({engine,profile,checks});console.log(profile+' / '+engine+': '+checks.length+' CIMD policy checks passed');
 }finally{await h.close();a.close();}
}
const esc=x=>String(x).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/cimd-policy.xml','<t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(r=>[...new Set(r.checks.map(c=>c.id))].map(id=>'<t:result scenario="'+id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+r.checks.filter(c=>c.id===id).length+'">'+r.checks.filter(c=>c.id===id).map(c=>'<t:check>'+esc(c.name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>');
