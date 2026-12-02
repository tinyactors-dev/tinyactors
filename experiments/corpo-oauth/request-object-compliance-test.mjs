import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation,startAfterSignIn} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {createPrivateKey,createPublicKey,sign} from 'node:crypto';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters as Adapters,hash,b64} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {sxmlPath} from './toolchain.mjs';

const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/request-object-compliance.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const pair={privateKey:createPrivateKey(unsafeFixtureKeys.corpo),publicKey:createPublicKey(unsafeFixtureKeys.corpo)},other={privateKey:createPrivateKey(unsafeFixtureKeys.google)};
const jwk={...pair.publicKey.export({format:'jwk'}),kid:'request-key',alg:'RS256',use:'sig'};
const unsecured=claims=>b64(JSON.stringify({alg:'none'}))+'.'+b64(JSON.stringify(claims))+'.';
const signed=(claims,key=pair.privateKey,header={alg:'RS256',kid:'request-key'})=>{const input=b64(JSON.stringify(header))+'.'+b64(JSON.stringify(claims));return input+'.'+sign('RSA-SHA256',Buffer.from(input),key).toString('base64url')};
function fields(response){return (response.body?.view==='form_post'||response.body?.view==='authorization_error')?new URLSearchParams(response.body.fields):new URLSearchParams(authorizationURL(response).search||authorizationURL(response).hash.slice(1))}

for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const random=createTestEntropy('request-input/'+engine);
 const adapters=new Adapters({seed:'request-effects/'+engine,authTimeAvailable:true}),host=new Type(adapters),driver=new Scenario(host,adapters),checks=[];
 driver.cfg=config(undefined,undefined,'oidc-dynamic');
 const check=(name,condition)=>{assert.ok(condition,name);checks.push(name)};
 const register=async(extra={})=>{const r=await driver.start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',response_types:['code','id_token'],grant_types:['authorization_code','implicit'],...extra});assert.equal(r.response.status,201,JSON.stringify(r.response));return r.response.body};
 const request=(client,extra={})=>({client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'openid mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',nonce:'outer-nonce',state:'outer-state',prompt:'consent',flow:random(),browserBinding:random(),...extra});
 const object=(client,extra={})=>({client_id:client.client_id,response_type:'code',scope:'openid mcp:read',...extra});
 // The error of a known client goes back to it after the sign-in (docs/PLAN.md decision 12).
 async function error(req){const r=(await startAfterSignIn(driver,adapters,req)).response;return r.status===400?r.body?.error:fields(r).get('error')}
 async function browser(req){
  const initial=await driver.start('authorize',req);assert.equal(initial.response.status,302,JSON.stringify(initial.response));const google=authorizationURL(initial.response);assert.equal(google.origin,'https://accounts.google.com');
  const code=adapters.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google});
  const consent=await driver.input(initial.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:req.browserBinding});assert.equal(consent.body.view,'consent',JSON.stringify(consent));
  return driver.input(initial.actor,'consent.submit',{csrf:consent.body.csrf,approve:true,browserBinding:req.browserBinding});
 }
 try{
  const uri='https://rp.example/objects/request.jwt',client=await register({request_uris:[uri],request_object_signing_alg:'none'});
  const value=unsecured(object(client,{state:'object-state',nonce:'object-nonce',scope:'openid',response_mode:'form_post',claims:{id_token:{auth_time:{essential:true}}},flow:'forbidden-flow',browserBinding:'forbidden-binding',requestId:'forbidden-request'}));
  const byValue=await browser(request(client,{request:value})),params=fields(byValue);
  check('Request Object response_mode overrides the outer query mode',byValue.status===200&&byValue.body.view==='form_post');
  check('Request Object state supersedes outer state',params.get('state')==='object-state');
  const tokens=(await driver.start('token',{client_id:client.client_id,grant_type:'authorization_code',code:params.get('code'),code_verifier:'v'.repeat(43)})).response;
  assert.equal(tokens.status,200,JSON.stringify(tokens));const identity=await adapters.verifyJWT('corpo',tokens.body.id_token);
  check('Request Object nonce and scope reach issued tokens',identity.valid&&identity.claims.nonce==='object-nonce'&&tokens.body.scope==='openid');
  check('Request Object cannot replace internal request and browser bindings',!!params.get('code')&&params.get('iss')===driver.cfg.issuer);
  adapters.documents.set(uri,{status:200,body:value});
  const byUri=await browser(request(client,{request_uri:uri}));
  check('Referenced Request Object parameters override outer values',byUri.status===200&&byUri.body.view==='form_post'&&fields(byUri).get('state')==='object-state');
  check('Registered Request URI invokes the document retrieval primitive',adapters.effects.some(e=>e.event==='http.request-object'&&e.data.url===uri));
  for(const mode of ['value','uri']){
   const attach=claims=>{const jwt=unsecured(claims);if(mode==='value')return {request:jwt};adapters.documents.set(uri,{status:200,body:jwt});return {request_uri:uri}};
   check(mode+': outer response_type is required',await error(request(client,{response_type:undefined,...attach(object(client))}))===(mode==='value'?'invalid_request_object':'invalid_request_uri'));
   check(mode+': outer client_id is required',await error(request(client,{client_id:undefined,...attach(object(client))}))==='invalid_request');
   check(mode+': object client_id must match outer client_id',await error(request(client,attach(object(client,{client_id:'other-client'}))))===(mode==='value'?'invalid_request_object':'invalid_request_uri'));
   check(mode+': object response_type must match outer response_type',await error(request(client,attach(object(client,{response_type:'id_token'}))))===(mode==='value'?'invalid_request_object':'invalid_request_uri'));
   check(mode+': outer scope must contain openid',await error(request(client,{scope:'mcp:read',...attach(object(client))}))===(mode==='value'?'invalid_request_object':'invalid_request_uri'));
   for(const nested of ['request','request_uri'])check(mode+': nested '+nested+' is rejected',await error(request(client,attach(object(client,{[nested]:'nested'}))))===(mode==='value'?'invalid_request_object':'invalid_request_uri'));
  }
  check('request and request_uri cannot be supplied together',await error(request(client,{request:value,request_uri:uri}))==='invalid_request_uri');
  const before=adapters.effects.filter(e=>e.event==='http.request-object').length;
  check('Unregistered Request URI is rejected before retrieval',await error(request(client,{request_uri:'https://attacker.example/request.jwt'}))==='invalid_request_uri'&&adapters.effects.filter(e=>e.event==='http.request-object').length===before);
  check('Insecure unsigned Request URI cannot be registered',(await driver.start('register',{redirect_uris:['https://rp.example/callback'],request_uris:['http://rp.example/request.jwt']})).response.status===400);
  for(const [name,document] of [['unreachable',{status:404,body:''}],['non-JWT',{status:200,body:'not a JWT'}],['non-string',{status:200,body:{}}],['empty',{status:200,body:''}]]){adapters.documents.set(uri,document);check(name+' Request URI is rejected',await error(request(client,{request_uri:uri}))==='invalid_request_uri')}
  const fragmentObjects=['fragment-one','fragment-two'].map(state=>unsecured({response_type:'code',scope:'openid mcp:read',state}));
  const fragmentUris=fragmentObjects.map(jwt=>uri+'#'+hash(jwt)),fragmentClient=await register({request_uris:fragmentUris,request_object_signing_alg:'none'});
  for(let index=0;index<fragmentUris.length;index++)adapters.documents.set(fragmentUris[index],{status:200,body:fragmentObjects[index]});
  check('Exactly registered fragment Request URI is accepted',fields(await browser(request(fragmentClient,{request_uri:fragmentUris[0]}))).get('state')==='fragment-one');
  for(const unregistered of [uri+'#unregistered-fragment',uri]){
   adapters.documents.set(unregistered,{status:200,body:fragmentObjects[0]});const before=adapters.effects.filter(e=>e.event==='http.request-object').length;
   check('Unregistered '+(unregistered.includes('#')?'fragment variant':'fragmentless variant')+' is rejected before retrieval',await error(request(fragmentClient,{request_uri:unregistered}))==='invalid_request_uri'&&adapters.effects.filter(e=>e.event==='http.request-object').length===before);
  }
  check('A separately preregistered fragment version is accepted',fields(await browser(request(fragmentClient,{request_uri:fragmentUris[1]}))).get('state')==='fragment-two');
  const signedUri='https://rp.example/objects/signed.jwt',signedClient=await register({jwks:{keys:[jwk]},request_uris:[signedUri],request_object_signing_alg:'RS256'}),base=object(signedClient,{iss:signedClient.client_id,aud:[driver.cfg.issuer],exp:driver.cfg.now+60,nbf:driver.cfg.now-1,iat:driver.cfg.now});
  const success=await browser(request(signedClient,{request:signed(base)}));check('Registered RS256 signature and issuer audience times are accepted',!!fields(success).get('code'));
  check('Signed Request Object may omit optional issuer and audience claims',!!fields(await browser(request(signedClient,{request:signed(object(signedClient))}))).get('code'));
  check('Unsecured Request Object requires an empty signature segment',await error(request(client,{request:unsecured(object(client))+'c2ln'}))==='invalid_request_object');
  check('Unsupported Request Object signing algorithm fails closed',await error(request(signedClient,{request:signed(base,pair.privateKey,{alg:'HS256',kid:'request-key'})}))==='invalid_request_object');
  check('Unsupported encrypted Request Object fails closed',await error(request(client,{request:'e30.ZW5jcnlwdGVk.aXY.Y2lwaGVy.dGFn'}))==='invalid_request_object');
  const jwksUri='https://rp.example/request-keys.json',remoteClient=await register({jwks_uri:jwksUri,request_object_signing_alg:'RS256'});
  adapters.documents.set(jwksUri,{status:200,body:{keys:[jwk]}});
  check('Request Object uses registered JWKS document fixture',!!fields(await browser(request(remoteClient,{request:signed(object(remoteClient))}))).get('code')&&adapters.effects.some(e=>e.event==='http.document'&&e.data.url===jwksUri));
  for(const [name,document] of [['unreachable',{status:404,body:{}}],['empty',{status:200,body:{keys:[]}}],['wrong key',{status:200,body:{keys:[{...createPublicKey(other.privateKey).export({format:'jwk'}),kid:'request-key',alg:'RS256'}]}}]]){
   adapters.documents.set(jwksUri,document);
   check(name+' registered JWKS fixture cannot validate Request Object',await error(request(remoteClient,{request:signed(object(remoteClient))}))==='invalid_request_object');
  }

  check('Registered RS256 cannot be downgraded to none',await error(request(signedClient,{request:unsecured(base)}))==='invalid_request_object');
  check('Signature must use the registered client key',await error(request(signedClient,{request:signed(base,other.privateKey)}))==='invalid_request_object');
  adapters.documents.set(signedUri,{status:200,body:signed(base)});
  check('Registered RS256 Request URI signature is accepted',!!fields(await browser(request(signedClient,{request_uri:signedUri}))).get('code'));
  adapters.documents.set(signedUri,{status:200,body:unsecured(base)});
  check('Referenced RS256 Request Object cannot downgrade to none',await error(request(signedClient,{request_uri:signedUri}))==='invalid_request_uri');
  adapters.documents.set(signedUri,{status:200,body:signed(base,other.privateKey)});
  check('Referenced signature must use the registered client key',await error(request(signedClient,{request_uri:signedUri}))==='invalid_request_uri');
  const invalid=[['issuer',{iss:'other-client'}],['audience',{aud:'https://other.example'}],['audience type',{aud:[driver.cfg.issuer,42]}],['expiration',{exp:driver.cfg.now-1}],['not-before',{nbf:driver.cfg.now+1}],['issued-at',{iat:driver.cfg.now+61}]];
  for(const [name,patch]of invalid)check('Invalid Request Object '+name+' is rejected',await error(request(signedClient,{request:signed({...base,...patch})}))==='invalid_request_object');
  for(const [encoding,owner,encode]of [['unsigned',client,unsecured],['signed',signedClient,signed]]){
   const payload=object(owner,{exp:driver.cfg.now+60.125,nbf:driver.cfg.now-.5,iat:driver.cfg.now+.25});
   check(encoding+': finite fractional NumericDates are accepted',!!fields(await browser(request(owner,{request:encode(payload)}))).get('code'));
   for(const [max_age,claims]of [[0,{id_token:{auth_time:{essential:true}}}],['0',JSON.stringify({id_token:{auth_time:{essential:true}}})]])check(encoding+': '+typeof max_age+' max_age and '+typeof claims+' claims retain valid forms',!!fields(await browser(request(owner,{request:encode({...payload,max_age,claims})}))).get('code'));
   const malformed=[['response_type',1],['scope',1],['prompt',1],['prompt',0],['state',0],['state',{marker:'unsafe-state-echo'}],['nonce',[]],['response_mode',{}],['redirect_uri',false],['client_id',0],['code_challenge',{}],['code_challenge_method',1],['ui_locales',{}],['claims_locales',1],['login_hint',false],['id_token_hint',1],['acr_values',[]],['display',0],['max_age',{}],['claims',7],['claims',[]],['claims',null],['exp','not-a-date'],['nbf',null],['iat',{}]];
   for(let index=0;index<malformed.length;index++){
    const [name,value]=malformed[index],started=await startAfterSignIn(driver,adapters,request(owner,{request:encode({...payload,[name]:value})})),response=started.response;
    check(encoding+': malformed '+name+' case '+index+' rejects before assembly',isAuthorizationNavigation(response)&&fields(response).get('error')==='invalid_request_object'&&fields(response).get('state')==='outer-state'&&!JSON.stringify(response).includes('unsafe-state-echo')&&!JSON.stringify(started.before).includes('unsafe-state-echo'));
   }
  }
  const normal=await browser(request(client,{request:unsecured(object(client,{state:'plain-mode-state'})),response_mode:'form_post'}));
  check('Outer parameters remain effective when omitted from Request Object',normal.body.view==='form_post'&&fields(normal).get('state')==='plain-mode-state');
  check('Assembled Request Object resource is validated by authorization policy',await error(request(client,{request:unsecured(object(client,{resource:'https://other.example/resource'}))}))==='invalid_target');
  check('Assembled Request Object unsupported response mode is rejected',await error(request(client,{request:unsecured(object(client,{response_mode:'unsupported'}))}))==='invalid_request');
  check('Assembled Request Object registration is validated normally',await error(request(client,{request:unsecured(object(client,{registration:'{}'}))}))==='registration_not_supported');
  driver.cfg=config();
  const strict=(await driver.start('register',{redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'})).response.body;
  check('Strict issuer rejects unsupported inline Request Object with specified error',await error(request(strict,{scope:'mcp:read',nonce:undefined,request:unsecured(object(strict))}))==='request_not_supported');
  check('Strict issuer rejects unsupported Request URI with specified error',await error(request(strict,{scope:'mcp:read',nonce:undefined,request_uri:uri}))==='request_uri_not_supported');
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared check '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' Request Object compliance checks passed');
 }finally{await host.close();adapters.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/request-object-compliance.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+(c.id==='request-object-profile-advertisement'?'oauth21':'oidc-dynamic')+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
