// OpenID Connect Core 3.3: the Hybrid Flow at the provider, on the complete profile
// that offers its response types, and its absence from one that does not.
// Deterministic processors, embedded TinyActors.
import {actorRuntimes,execFileSync,writeFileSync} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {oidcKit,evidence,settleChecks,authorizationURL} from './testing/oidc-kit.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/oidc-hybrid.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const halfHash=value=>createHash('sha256').update(value).digest().subarray(0,16).toString('base64url');

for(const [engine,Type] of actorRuntimes([['tinyactors-embedded',EmbeddedHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),checks=[],random=createTestEntropy('oidc-hybrid/'+engine);
 const check=(name,condition)=>{assert.ok(condition,engine+': '+name);checks.push(name)};
 const complete={...config(undefined,undefined,'complete'),authenticationProcessor:'urn:corpo:authentication'},strict={...config(undefined,undefined,'oidc-dynamic'),authenticationProcessor:'urn:corpo:authentication'};
 d.cfg=complete;const kit=oidcKit(d,a,random);
 const fragment=flow=>{const url=authorizationURL(flow.response);return {url,query:url.search,params:new URLSearchParams(url.hash.slice(1))}};
 try{
  const client=await kit.register({client_name:'Hybrid RP',redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code','implicit','refresh_token'],response_types:['code id_token','code token','code id_token token'],scope:'openid mcp:read offline_access'});
  check('A client registers the Hybrid Flow response types where the profile offers them',JSON.stringify(client.response_types)==='["code id_token","code token","code id_token token"]');

  // code id_token
  const one=await kit.authorize(client,{response_type:'code id_token',scope:'openid mcp:read'}),f1=fragment(one),idOne=await kit.verify(f1.params.get('id_token'));
  check('code id_token returns a code and an ID token in the fragment, with state and iss',one.response.status===302&&f1.query===''&&!!f1.params.get('code')&&!!f1.params.get('id_token')&&f1.params.get('state')===one.req.state&&f1.params.get('iss')===complete.issuer&&!f1.params.has('access_token'));
  check('The ID token carries the request\'s nonce',idOne.nonce===one.req.nonce);
  check('The ID token issued with a code carries c_hash, the left half of the code\'s SHA-256 digest',idOne.c_hash===halfHash(f1.params.get('code')));
  check('Without an access token, the front-channel ID token has no at_hash',idOne.at_hash===undefined);
  const tokenOne=await kit.token(client,f1.params.get('code')),idTokenEndpoint=await kit.verify(tokenOne.body.id_token);
  check('The code is redeemed at the Token Endpoint for an access token and an ID token',tokenOne.status===200&&!!tokenOne.body.access_token&&!!tokenOne.body.id_token);
  check('The ID tokens of both endpoints have identical iss and sub',idTokenEndpoint.iss===idOne.iss&&idTokenEndpoint.sub===idOne.sub);
  check('The authentication Claims of both ID tokens are the same',idTokenEndpoint.auth_time===idOne.auth_time&&idTokenEndpoint.acr===idOne.acr&&idTokenEndpoint.nonce===idOne.nonce&&idTokenEndpoint.aud===idOne.aud);
  check('The Token Endpoint\'s ID token carries c_hash of the code it answers',idTokenEndpoint.c_hash===halfHash(f1.params.get('code')));
  check('The Token Endpoint\'s ID token is valid as an Authorization Code Flow ID token',idTokenEndpoint.aud===client.client_id&&idTokenEndpoint.exp>idTokenEndpoint.iat);

  // code token
  const two=await kit.authorize(client,{response_type:'code token',scope:'openid mcp:read',nonce:undefined}),f2=fragment(two);
  check('code token returns a code and an access token, and no ID token',two.response.status===302&&!!f2.params.get('code')&&!!f2.params.get('access_token')&&f2.params.get('token_type')==='Bearer'&&!f2.params.has('id_token'));
  check('A nonce is optional for code token',!two.req.nonce&&two.response.status===302);
  check('The front-channel access token opens the protected resource',(await d.resource(f2.params.get('access_token'))).status===200);
  const tokenTwo=await kit.token(client,f2.params.get('code'));
  check('The Token Endpoint issues an access token of its own, different from the front channel\'s',tokenTwo.status===200&&tokenTwo.body.access_token!==f2.params.get('access_token')&&(await d.resource(tokenTwo.body.access_token)).status===200);

  // code id_token token
  const three=await kit.authorize(client,{response_type:'code id_token token',scope:'openid mcp:read'}),f3=fragment(three),idThree=await kit.verify(f3.params.get('id_token'));
  check('code id_token token returns a code, an ID token and an access token',!!f3.params.get('code')&&!!f3.params.get('id_token')&&!!f3.params.get('access_token'));
  check('An ID token issued with an access token carries at_hash',idThree.at_hash===halfHash(f3.params.get('access_token')));
  check('An ID token issued with a code and an access token also carries c_hash',idThree.c_hash===halfHash(f3.params.get('code')));
  const tokenThree=await kit.token(client,f3.params.get('code')),idThreeToken=await kit.verify(tokenThree.body.id_token);
  check('code id_token token: the Token Endpoint\'s ID token has the same iss and sub',idThreeToken.iss===idThree.iss&&idThreeToken.sub===idThree.sub);

  // validation and errors
  for(const type of ['code id_token','code id_token token']){const noNonce=await kit.authorize(client,{response_type:type,scope:'openid mcp:read',nonce:undefined});
   check(type+' without a nonce is refused, in the fragment',fragment(noNonce).params.get('error')==='invalid_request'&&fragment(noNonce).query===''&&!fragment(noNonce).params.has('code'));}
  const denied=await kit.authorize(client,{response_type:'code id_token',scope:'openid mcp:read'},{approve:false}),fd=fragment(denied);
  check('An error response of the Hybrid Flow is returned in the fragment',fd.params.get('error')==='access_denied'&&fd.params.get('state')===denied.req.state&&fd.query==='');
  const query=await kit.authorize(client,{response_type:'code id_token',scope:'openid mcp:read',response_mode:'query'});
  check('A Hybrid Flow response is never in the query',fragment(query).params.get('error')==='invalid_request'&&!fragment(query).params.has('code'));
  const noPKCE=await kit.authorize(client,{response_type:'code id_token',scope:'openid mcp:read',code_challenge:undefined,code_challenge_method:undefined});
  check('A Hybrid Flow request that issues a code needs PKCE',fragment(noPKCE).params.get('error')==='invalid_request');
  const offline=await kit.authorize(client,{response_type:'code id_token',scope:'openid mcp:read offline_access'}),offlineToken=await kit.token(client,fragment(offline).params.get('code'));
  check('offline_access is kept for a response type that returns a code',offlineToken.status===200&&offlineToken.body.scope==='openid mcp:read offline_access'&&!!offlineToken.body.refresh_token);
  const replay=await kit.token(client,f1.params.get('code'));
  check('A Hybrid Flow code is single use like any other',replay.status===400&&replay.body.error==='invalid_grant');

  // A profile that does not offer the Hybrid Flow.
  d.cfg=strict;
  const strictClient=await kit.register({redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code','implicit'],response_types:['code','id_token']},strict);
  const unsupported=await kit.authorize(strictClient,{response_type:'code id_token',scope:'openid mcp:read'});
  check('An issuer whose profile does not offer the Hybrid Flow answers unsupported_response_type',fragment(unsupported).url.searchParams.get('error')==='unsupported_response_type');
  const refusedRegistration=(await d.start('register',{redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code','implicit'],response_types:['code id_token']})).response;
  check('Nor can a client register a Hybrid Flow response type there',refusedRegistration.status===400);
  d.cfg=complete;

  settleChecks(cases,checks);
  results.push({engine,checks});console.log(engine+': '+checks.length+' Hybrid Flow checks passed');
 }finally{await h.close();a.close()}
}
writeFileSync('evidence/oidc-hybrid.xml',evidence(cases,results,fingerprint));
