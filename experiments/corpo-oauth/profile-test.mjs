import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import { XStateHost } from './xstate-runtime.mjs';
import assert from 'node:assert/strict';
import { writeFileSync } from 'node:fs';
import {DeterministicAdapters as Adapters,hash,NOW} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import { CLIHost,EmbeddedHost } from './hosts.mjs';
import { publicAddress } from './document-fetch.mjs';
const all=[];
for(const [mode,Type] of actorRuntimes([['cli',CLIHost],['embedded',EmbeddedHost],['xstate',XStateHost]])){
 const random=createTestEntropy('profile-input/'+mode);
 const adapters=new Adapters({seed:'profile-effects/'+mode}),host=new Type(adapters),scenario=new Scenario(host,adapters),checks=[];
 scenario.cfg=config(undefined,undefined,'oidc-dynamic');
 const ok=(name,condition)=>{assert.ok(condition,name);checks.push(name)};
 const start=async(chart,input)=>(await scenario.start(chart,input)).response;
 const register=async(meta)=>{const r=await start('register',{redirect_uris:['https://client.example/cb'],...meta});assert.equal(r.status,201);return r.body};
 async function authorize(client,patch={},fixture={}){
  const verifier=random(),nonce=random(),browserBinding=random();
  const request={client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'mcp:read openid offline_access',prompt:'consent',state:random(),nonce,resource:scenario.cfg.resource,code_challenge:hash(verifier),code_challenge_method:'S256',browserBinding,flow:random(),...patch};
  let {actor,response,req}=await scenario.start('authorize',request),upstream;
  if(response.headers.Location?.startsWith(scenario.cfg.googleAuthorization)){
   const google=authorizationURL(response);upstream=google;const code=adapters.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google,...fixture});
   response=await scenario.input(actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:request.browserBinding});
  }
  if(response.body?.view==='consent')response=await scenario.input(actor,'consent.submit',{csrf:response.body.csrf,approve:true,browserBinding:request.browserBinding});
  const code=response.headers.Location?authorizationURL(response).searchParams.get('code'):response.body?.fields?.code;
  return {response,req,actor,nonce,verifier,code,client,upstream};
 }
 function auth(client,secret=client.client_secret){return client.token_endpoint_auth_method==='none'?{client_id:client.client_id}:{client_id:client.client_id,client_secret:secret,authMethod:client.token_endpoint_auth_method}}
 async function exchange(g,patch={}){return start('token',{grant_type:'authorization_code',...auth(g.client),code:g.code,code_verifier:g.verifier,redirect_uri:g.req.redirect_uri,resource:scenario.cfg.resource,...patch})}
 const refresh=async(client,token,patch={})=>start('token',{grant_type:'refresh_token',...auth(client),refresh_token:token,...patch});
 try{
  const confidential=await register({grant_types:['authorization_code','refresh_token']});
  scenario.cfg.introspectionClientIds=[confidential.client_id];
  ok('DCR defaults to code, confidential Basic client and issues secret',confidential.token_endpoint_auth_method==='client_secret_basic' && confidential.response_types[0]==='code' && typeof confidential.client_secret==='string');
  const stored=(await adapters.perform('urn:corpo:store','get',{namespace:'clients',key:confidential.client_id},'test-inspection'))[1].value;ok('DCR stores only a secret hash',!stored.client_secret && !JSON.stringify(stored).includes(confidential.client_secret));
  const pub=await register({token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token']});
  ok('DCR accepts absent client name and response types',pub.client_name==='MCP client' && pub.response_types[0]==='code');
  ok('DCR rejects fragments',(await start('register',{redirect_uris:['https://client.example/cb#fragment']})).status===400);
  ok('DCR rejects wildcard/insecure URI',(await start('register',{redirect_uris:['http://arbitrary.example/cb']})).status===400);
  ok('DCR rejects wildcard redirect hosts',(await start('register',{redirect_uris:['https://*.example/cb']})).status===400);
  const n=await register({application_type:'native',redirect_uris:['http://127.0.0.1:2000/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token']});
  const native=await authorize(n,{redirect_uri:'http://127.0.0.1:54321/cb',scope:'mcp:read'});ok('native loopback port exception works',!!native.code);
  const unsupported=await authorize(pub,{response_type:'token'});ok('protocol error redirects to validated URI',isAuthorizationNavigation(unsupported.response) && authorizationURL(unsupported.response).searchParams.get('error')==='unsupported_response_type');
  const invalid=await authorize(pub,{redirect_uri:'https://attacker.example/cb'});ok('invalid callback never receives a redirect',invalid.response.status===400 && !invalid.response.headers.Location);
  const silent=await authorize(pub,{prompt:'none'});ok('prompt none without session returns login_required',authorizationURL(silent.response).searchParams.get('error')==='login_required');
  const badprompt=await authorize(pub,{prompt:'none consent'});ok('none plus interactive prompt rejected',authorizationURL(badprompt.response).searchParams.get('error')==='invalid_request');
  const form=await authorize(pub,{response_mode:'form_post'});ok('form_post returns bound action and fields',form.response.body.view==='form_post' && form.response.body.action===pub.redirect_uris[0] && !!form.code);
  const g=await authorize(confidential);const tokens=await exchange(g);assert.equal(tokens.status,200);
  ok('confidential code flow issues access, ID and refresh tokens',!!tokens.body.access_token && !!tokens.body.id_token && !!tokens.body.refresh_token);
  ok('wrong confidential secret rejected with 401',(await exchange(g,{client_secret:'wrong'})).status===401);
  const claims=(await adapters.verifyJWT('corpo',tokens.body.id_token)).claims;ok('ordinary ID token omits unverified authentication time and retains nonce',claims.auth_time===undefined && claims.nonce===g.nonce);
  const userinfo=await start('userinfo',{bearer:tokens.body.access_token});ok('UserInfo returns stable matching subject',userinfo.status===200 && userinfo.body.sub===claims.sub);
  const active=await start('introspect',{...auth(confidential),token:tokens.body.access_token});ok('authenticated introspection reports active token',active.body.active===true && active.body.sub===claims.sub);
  ok('public client cannot use introspection',(await start('introspect',{...auth(pub),token:tokens.body.access_token})).body.error==='invalid_client');
  ok('refresh scope escalation rejected',(await refresh(confidential,tokens.body.refresh_token,{scope:'admin'})).status===400);
  ok('refresh resource switch rejected',(await refresh(confidential,tokens.body.refresh_token,{resource:'https://attacker.example'})).status===400);
  const rotated=await refresh(confidential,tokens.body.refresh_token,{scope:'mcp:read'});ok('refresh rotates token and narrows scope',rotated.status===200 && rotated.body.refresh_token!==tokens.body.refresh_token && rotated.body.scope==='mcp:read' && !rotated.body.id_token);
  ok('rotated access token opens MCP',(await scenario.resource(rotated.body.access_token)).status===200);
  ok('refresh reuse denied',(await refresh(confidential,tokens.body.refresh_token)).status===400);
  ok('refresh reuse revokes issued token family',(await scenario.resource(rotated.body.access_token)).status===401);
  ok('introspection reflects family revocation',(await start('introspect',{...auth(confidential),token:rotated.body.access_token})).body.active===false);
  const fresh=await authorize(confidential),freshTokens=await exchange(fresh);
  ok('revocation returns 200',(await start('revoke',{...auth(confidential),token:freshTokens.body.refresh_token})).status===200);
  ok('revoking refresh invalidates family access',(await scenario.resource(freshTokens.body.access_token)).status===401);
  ok('unknown token revocation is idempotent',(await start('revoke',{...auth(confidential),token:'unknown'})).status===200);
  const age=await authorize(pub,{max_age:'0'},{authTimeAvailable:true});const aged=await exchange(age);
  ok('max_age requests essential provider time and accepts a verified age bound',aged.status===200 && (await adapters.verifyJWT('corpo',aged.body.id_token)).claims.auth_time===NOW && JSON.parse(age.upstream.searchParams.get('claims')).id_token.auth_time.essential===true && !age.upstream.searchParams.has('max_age') && age.upstream.searchParams.get('prompt')!=='login');
  const missingTime=await authorize(pub,{max_age:'30'});
  ok('max_age fails closed when Google omits authentication time',isAuthorizationNavigation(missingTime.response)&&authorizationURL(missingTime.response).searchParams.get('error')==='login_required'&&!missingTime.code);
  const previousProviderTime=adapters.googleAuthTime;adapters.googleAuthTime=NOW-30;
  const staleTime=await authorize(pub,{max_age:'1'},{authTimeAvailable:true});adapters.googleAuthTime=previousProviderTime;
  ok('fresh token receipt cannot replace a stale provider authentication event',isAuthorizationNavigation(staleTime.response)&&authorizationURL(staleTime.response).searchParams.get('error')==='login_required'&&!staleTime.code);
  const requireTime=await register({token_endpoint_auth_method:'none',require_auth_time:true});
  const requiredMissing=await authorize(requireTime,{scope:'openid mcp:read'});
  ok('registered require_auth_time rejects an unavailable provider claim',isAuthorizationNavigation(requiredMissing.response)&&authorizationURL(requiredMissing.response).searchParams.get('error')==='login_required'&&JSON.parse(requiredMissing.upstream.searchParams.get('claims')).id_token.auth_time.essential===true);
  const requiredPresent=await exchange(await authorize(requireTime,{scope:'openid mcp:read'},{authTimeAvailable:true}));
  ok('registered require_auth_time returns only verified provider time',requiredPresent.status===200&&(await adapters.verifyJWT('corpo',requiredPresent.body.id_token)).claims.auth_time===NOW);

  const noNonce=await authorize(pub,{nonce:undefined,state:undefined,scope:'openid mcp:read'});const noNonceTokens=await exchange(noNonce);
  ok('OAuth state and OIDC code-flow nonce are optional',noNonceTokens.status===200 && !(await adapters.verifyJWT('corpo',noNonceTokens.body.id_token)).claims.nonce);
  const sessionFlow=await authorize(pub,{scope:'mcp:read'});
  const reuse=await authorize(pub,{browserBinding:sessionFlow.req.browserBinding,scope:'mcp:read',prompt:'none'});
  ok('silent authorization reuses matching session and consent',!!reuse.code);
  const sessionRecord=(await adapters.perform('urn:corpo:store','get',{namespace:'sessions',key:sessionFlow.req.browserBinding},'test-inspection'))[1].value;
  ok('ordinary session lifetime is local without inventing provider authentication time',sessionRecord.auth_time===null&&sessionRecord.auth_time_verified===false&&sessionRecord.expires===sessionRecord.created_at+3600);
  const unavailableSilent=await authorize(pub,{browserBinding:sessionFlow.req.browserBinding,scope:'mcp:read',prompt:'none',max_age:'10'});
  ok('an ordinary unverified session cannot satisfy a silent authentication age request',isAuthorizationNavigation(unavailableSilent.response)&&authorizationURL(unavailableSilent.response).searchParams.get('error')==='login_required'&&!unavailableSilent.upstream);

  const url='https://client.example/metadata.json';
  adapters.documents.set(url,{status:200,body:{client_id:url,client_name:'URL Client',redirect_uris:['https://client.example/cb'],token_endpoint_auth_method:'none'}});
  const cimd={client_id:url,redirect_uris:['https://client.example/cb'],token_endpoint_auth_method:'none'};
  const cg=await authorize(cimd,{scope:'mcp:read'});ok('CIMD client authorizes and redeems without DCR',(await exchange(cg)).status===200);
  adapters.documents.set(url,{status:200,body:{client_id:'https://other.example/id',client_name:'Bad',redirect_uris:['https://client.example/cb']}});
  ok('CIMD identifier mismatch rejected',(await authorize(cimd,{scope:'mcp:read'})).response.status===400);
  ok('SSRF address filter rejects local and private destinations',['127.0.0.1','10.0.0.1','169.254.169.254','172.16.0.1','192.168.0.1','::1','::ffff:127.0.0.1','fc00::1'].every(ip=>!publicAddress(ip)));
  scenario.cfg=config(undefined,undefined,'oauth21');
  const strictPublic=await register({token_endpoint_auth_method:'none'});
  ok('strict issuer DCR defaults exclusively to the MCP scope',strictPublic.scope==='mcp:read');
  const strictCode=await authorize(strictPublic,{scope:'mcp:read'}),strictTokens=await exchange(strictCode);
  ok('strict issuer redeems a PKCE code without an ID token',strictTokens.status===200&&!!strictTokens.body.access_token&&!strictTokens.body.id_token&&strictTokens.body.scope==='mcp:read');
  for(const scope of ['openid','offline_access']){
   const rejected=await authorize(strictPublic,{scope:'mcp:read '+scope});
   ok('strict issuer rejects '+scope+' scope',isAuthorizationNavigation(rejected.response)&&authorizationURL(rejected.response).searchParams.get('error')==='invalid_scope');
  }
  const missingProof=await authorize(strictPublic,{scope:'mcp:read',code_challenge:undefined,code_challenge_method:undefined});
  ok('strict issuer still requires S256 PKCE',isAuthorizationNavigation(missingProof.response)&&authorizationURL(missingProof.response).searchParams.get('error')==='invalid_request');
  ok('strict issuer rejects implicit registration',(await start('register',{redirect_uris:['https://client.example/cb'],grant_types:['implicit'],response_types:['id_token'],token_endpoint_auth_method:'none'})).status===400);
  const strictNative=await register({application_type:'native',redirect_uris:['http://127.0.0.1:2100/cb'],token_endpoint_auth_method:'none'});
  const strictNativeGrant=await authorize(strictNative,{scope:'mcp:read',redirect_uri:'http://127.0.0.1:54322/cb'});
  ok('strict issuer retains native IP loopback port binding',!!strictNativeGrant.code&&(await exchange(strictNativeGrant)).status===200);
  const strictMetadata='https://client.example/strict-metadata.json';
  adapters.documents.set(strictMetadata,{status:200,body:{client_id:strictMetadata,client_name:'Strict URL Client',redirect_uris:['https://client.example/cb'],token_endpoint_auth_method:'none'}});
  const strictCimd={client_id:strictMetadata,redirect_uris:['https://client.example/cb'],token_endpoint_auth_method:'none'};
  const strictCimdTokens=await exchange(await authorize(strictCimd,{scope:'mcp:read'}));
  ok('strict issuer CIMD code redemption remains OAuth-only',strictCimdTokens.status===200&&!!strictCimdTokens.body.access_token&&!strictCimdTokens.body.id_token);
  all.push({mode,status:'passed',checks});console.log(`${mode}: ${checks.length} additional profile checks passed`);
 }finally{await host.close();adapters.close()}
}
writeFileSync('evidence/profile-results.json',JSON.stringify(all,null,2));
