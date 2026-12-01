import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters as Adapters,hash} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {sxmlPath} from './toolchain.mjs';

const source='scenarios/registration-compliance.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+source,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const publicKey=new Adapters().keys.google.publicKey.export({format:'jwk'});
const results=[],unicodeResults=[],jwksResults=[],descriptionResults=[];
// The whole suite runs once per issuer profile, and each result records the profile it ran under.
for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const suiteProfile of ['oauth21','oidc-dynamic']){
 const adapters=new Adapters(),host=new Type(adapters),driver=new Scenario(host,adapters),checks=[],random=adapters.random.bind(adapters);
 const check=(name,value)=>{assert.ok(value,name);checks.push(name)};
 const base={redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'};
 let currentProfile=suiteProfile;
 async function register(metadata={},profile=currentProfile){
  driver.cfg=config(undefined,undefined,profile);
  return (await driver.start('register',{...base,...metadata})).response;
 }
 async function denied(metadata,error='invalid_client_metadata',profile=currentProfile){
  const response=await register(metadata,profile);
  assert.equal(response.status,400,JSON.stringify(response));
  assert.equal(response.body.error,error,JSON.stringify(response));
  assertDescription(response);
 }
 function assertDescription(response){if(Object.hasOwn(response.body,'error_description')){assert.equal(typeof response.body.error_description,'string');assert.ok(response.body.error_description.length>0);assert.match(response.body.error_description,/^[\x20-\x7e]+$/);}}
 const implicit={grant_types:['implicit'],response_types:['id_token']};
 const key={...publicKey,kid:'registration-key',use:'sig',alg:'RS256',key_ops:['verify']};
 try{
  for(const profile of ['oauth21','oidc-dynamic']){
   const redirectAlias='redirect\uFF3Furis',methodAlias='token_endpoint_auth\uFF3Fmethod',wideNone='\uFF4E\uFF4F\uFF4E\uFF45';
   assert.equal(redirectAlias.normalize('NFKC'),'redirect_uris');assert.equal(methodAlias.normalize('NFKC'),'token_endpoint_auth_method');assert.equal(wideNone.normalize('NFKC'),'none');
   await denied({redirect_uris:undefined,[redirectAlias]:base.redirect_uris},'invalid_redirect_uri',profile);
   const unknownMethodName=await register({token_endpoint_auth_method:undefined,[methodAlias]:'none'},profile);
   assert.equal(unknownMethodName.status,201);assert.equal(unknownMethodName.body.token_endpoint_auth_method,'client_secret_basic');assert.equal(typeof unknownMethodName.body.client_secret,'string');assert.ok(unknownMethodName.body.client_secret.length>0);assert.equal(Object.hasOwn(unknownMethodName.body,methodAlias),false);
   await denied({token_endpoint_auth_method:wideNone},'invalid_client_metadata',profile);
   const nfc='Caf\u00E9',nfd='Cafe\u0301';assert.notEqual(nfc,nfd);assert.equal(nfc.normalize('NFC'),nfd.normalize('NFC'));
   const firstName=await register({client_name:nfc},profile),secondName=await register({client_name:nfd},profile);
   assert.equal(firstName.status,201);assert.equal(secondName.status,201);assert.equal(firstName.body.client_name,nfc);assert.equal(secondName.body.client_name,nfd);assert.notEqual(firstName.body.client_name,secondName.body.client_name);
   for(const response of [firstName,secondName]){const record=(await adapters.perform('urn:corpo:store','get',{namespace:'clients',key:response.body.client_id},'unicode-registration-inspection'))[1];assert.ok(record.found);assert.equal(record.value.client_name,response.body.client_name);}
   unicodeResults.push({engine,profile});
   for(const redirect_uris of [undefined,[],['https://rp.example/callback#fragment'],['https://rp.example/callback','javascript:alert(1)']]){
    const bad=await register({redirect_uris},profile);assert.equal(bad.status,400);assert.equal(bad.body.error,'invalid_redirect_uri');
   }
   const entropyStart=adapters.effects.length,defaults=await register({},profile);assert.equal(defaults.status,201);const allocation=adapters.effects.slice(entropyStart);assert.equal(allocation.find(e=>e.type==='urn:corpo:crypto'&&e.event==='random').data.count,1);assert.equal(allocation.some(e=>e.type==='urn:corpo:crypto'&&e.event==='hash'),false);
   assert.deepEqual(defaults.body.redirect_uris,base.redirect_uris);
   assert.deepEqual(defaults.body.grant_types,['authorization_code']);assert.deepEqual(defaults.body.response_types,['code']);
   assert.equal(defaults.body.scope,config(undefined,undefined,profile).scopes);
   if(profile==='oidc-dynamic'){assert.equal(defaults.body.subject_type,'public');assert.equal(defaults.body.id_token_signed_response_alg,'RS256');assert.equal(Object.hasOwn(defaults.body,'request_object_signing_alg'),false);assert.equal(defaults.body.require_auth_time,false);}else{for(const key of ['subject_type','id_token_signed_response_alg','request_object_signing_alg','require_auth_time'])assert.equal(Object.hasOwn(defaults.body,key),false);}
   driver.cfg=config(undefined,undefined,profile);
   const codeRequest={client_id:defaults.body.client_id,redirect_uri:base.redirect_uris[0],response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',flow:random(),browserBinding:random()};
   const codeResponse=(await driver.start('authorize',codeRequest)).response;assert.ok(isAuthorizationNavigation(codeResponse));assert.equal(authorizationURL(codeResponse).origin,'https://accounts.google.com');
   const recognized=(await driver.start('token',{grant_type:'authorization_code',client_id:defaults.body.client_id,redirect_uri:base.redirect_uris[0],code:'unknown-code',code_verifier:'v'.repeat(43)})).response;assert.equal(recognized.status,400);assert.equal(recognized.body.error,'invalid_grant');
   const misnamed=(await driver.start('token',{grant_type:'code',client_id:defaults.body.client_id})).response;assert.equal(misnamed.status,400);assert.equal(misnamed.body.error,'unsupported_grant_type');

   const scoped=await register({scope:'mcp:read'},profile);assert.equal(scoped.status,201);assert.equal(scoped.body.scope,'mcp:read');
   for(const scope of ['', ' ', ' mcp:read', 'mcp:read ', 'mcp:read  mcp:read', 'mcp:read\tmcp:read', 'mcp:read\nmcp:read', 'mcp:read\r', 'mcp:read\u00a0mcp:read', 'mcp:read 雪', 'mcp:read "quoted"', 'mcp:read back\\slash', 'unoffered'])await denied({scope},'invalid_client_metadata',profile);
   for(const scope of [config(undefined,undefined,profile).scopes.split(' ').reverse().join(' '),'mcp:read mcp:read']){
    const response=await register({scope},profile);assert.equal(response.status,201);assert.equal(response.body.scope,scope);
   }
   const contacts=['support@example.com','security@example.com'];
   const metadata={client_name:'Klient 日本語',contacts,client_uri:'https://rp.example/about',logo_uri:'https://rp.example/logo.png',tos_uri:'https://rp.example/terms',policy_uri:'https://rp.example/privacy',unknown_extension:{must:'be ignored'},client_id:'attacker-id',client_secret:'attacker-secret'};
   const registered=await register(metadata,profile);assert.equal(registered.status,201);assert.deepEqual(registered.body.contacts,contacts);assert.equal(registered.body.client_name,metadata.client_name);
   assert.equal(Object.hasOwn(registered.body,'unknown_extension'),false);assert.equal(Object.hasOwn(registered.body,'client_secret'),false);assert.notEqual(registered.body.client_id,'attacker-id');
   const stored=(await adapters.perform('urn:corpo:store','get',{namespace:'clients',key:registered.body.client_id},'registration-test'))[1];assert.equal(stored.found,true);
   const safe={...stored.value};delete safe.client_secret_hash;assert.deepEqual(registered.body,safe);
   for(const field of ['client_uri','logo_uri','tos_uri','policy_uri'])assert.equal(registered.body[field],metadata[field]);
   const one=await register({token_endpoint_auth_method:'client_secret_basic'},profile),two=await register({token_endpoint_auth_method:'client_secret_basic'},profile);
   for(const response of [one,two]){assert.equal(response.status,201);assert.equal(typeof response.body.client_id,'string');assert.ok(response.body.client_id.length>0);assert.equal(typeof response.body.client_secret,'string');assert.ok(response.body.client_secret.length>0);assert.equal(response.body.client_id_issued_at,adapters.now());assert.equal(response.body.client_secret_expires_at,0);assert.equal(Object.hasOwn(response.body,'client_secret_hash'),false)}
   assert.notEqual(one.body.client_id,two.body.client_id);assert.notEqual(one.body.client_secret,two.body.client_secret);
   const receive=adapters.receive.bind(adapters),forcedSecret='forced-registration-secret-'+profile;
   adapters.receive=async(type,event,data,session)=>{const reply=await receive(type,event,data,session);if(type==='urn:corpo:crypto'&&event==='random'&&data.count===2)reply[1].values[1]=forcedSecret;return reply};
   try{
    const firstCollision=await register({token_endpoint_auth_method:'client_secret_basic'},profile);assert.equal(firstCollision.status,201);assert.equal(firstCollision.body.client_secret,forcedSecret);
    const before=adapters.records.size,effectStart=adapters.effects.length,secondCollision=await register({token_endpoint_auth_method:'client_secret_basic'},profile);assert.equal(secondCollision.status,503);assert.equal(adapters.records.size,before);assert.equal(Object.hasOwn(secondCollision.body,'client_secret'),false);
    const rejectedInsert=adapters.effects.slice(effectStart).find(e=>e.type==='urn:corpo:store'&&e.event==='insert');assert.ok(rejectedInsert);assert.notEqual(rejectedInsert.data.key,firstCollision.body.client_id);assert.equal((await adapters.perform('urn:corpo:store','get',{namespace:'clients',key:rejectedInsert.data.key},'secret-collision-inspection'))[1].found,false);
    for(let n=0;n<2;n++)assert.equal((await register({token_endpoint_auth_method:'none'},profile)).status,201);
   }finally{adapters.receive=receive}

   for(const invalid of [{application_type:''},{token_endpoint_auth_method:''},{contacts:[42]},{scope:'unoffered'},{token_endpoint_auth_method:'unsupported'},{grant_types:['implicit'],response_types:['code']},{grant_types:['authorization_code'],response_types:['id_token']}]){
    const error=await register(invalid,profile);assert.equal(error.status,400);assert.equal(error.body.error,'invalid_client_metadata');assert.match(error.body.error,/^[\x20-\x7e]+$/);assertDescription(error);
   }
   descriptionResults.push({engine,profile});
  }
  check('Confusable metadata keys cannot satisfy redirect requirements or weaken default client authentication',true);
  check('Unicode compatibility equivalents of authentication values remain unsupported',true);
  check('Canonically equivalent Unicode client names remain distinct and unchanged in stored metadata',true);
  check('Both issuer profiles reject empty and malformed metadata scope grammar',true);
  check('Both issuer profiles preserve valid scope ordering and repeated tokens',true);
  check('Both issuer profiles require registered fragment-free redirect URI arrays',true);
  check('Both issuer profiles default to authorization_code and code',true);
  check('Both issuer profiles register default and explicitly narrowed scopes',true);
  check('Both issuer profiles preserve contacts and recognized metadata while ignoring unknown fields',true);
  check('Registration returns all stored public metadata and ignores client-chosen credentials',true);
  check('Confidential registrations issue distinct identifiers and secrets with issuance and expiry fields',true);
  check('A forced duplicate confidential secret fails atomically while public registrations remain independent',true);
  check('Invalid and inconsistent metadata returns a required ASCII invalid_client_metadata error',true);
  check('Registration validation error descriptions are optional nonempty human-readable ASCII',true);
  for(const redirect of ['http://localhost/cb','http://127.0.0.1:9000/cb','http://[::1]:9000/cb','https://localhost/cb']){
   await denied({...implicit,redirect_uris:[redirect]},'invalid_redirect_uri','oidc-dynamic');
  }
  check('OIDC web implicit rejects HTTP redirects and HTTPS localhost',true);
  check('OIDC web implicit accepts an HTTPS web redirect',(await register(implicit,'oidc-dynamic')).status===201);
  await denied({application_type:'native',redirect_uris:['https://rp.example/callback']},'invalid_redirect_uri','oidc-dynamic');
  check('OIDC native registration rejects web HTTPS redirects',true);
  for(const redirect of ['ee.example.app:/callback','http://localhost:9000/cb','http://127.0.0.1:9000/cb','http://[::1]:9000/cb']){
   assert.equal((await register({application_type:'native',redirect_uris:[redirect]},'oidc-dynamic')).status,201,redirect);
  }
  check('OIDC native registration accepts custom schemes and HTTP loopback',true);
  check('OAuth21 preserves native HTTPS redirects',(await register({application_type:'native'},'oauth21')).status===201);
  const native=await register({application_type:'native',redirect_uris:['http://127.0.0.1:9000/cb']},'oauth21');
  const nativeAuth=await driver.start('authorize',{client_id:native.body.client_id,redirect_uri:'http://127.0.0.1:43210/cb',response_type:'code',scope:'mcp:read',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',flow:random(),browserBinding:random()});
  check('OAuth21 preserves native IP loopback port variation',isAuthorizationNavigation(nativeAuth.response)&&authorizationURL(nativeAuth.response).origin==='https://accounts.google.com');

  // From here the suite exercises OpenID registration metadata (default_max_age,
  // require_auth_time, ID tokens), which only the Dynamic profile offers.
  currentProfile='oidc-dynamic';
  async function ageCallback(started,request,availability){
   assert.equal(started.response.status,302,JSON.stringify(started.response));
   const upstream=authorizationURL(started.response);assert.equal(upstream.origin,'https://accounts.google.com');
   assert.equal(JSON.parse(upstream.searchParams.get('claims')).id_token.auth_time.essential,true);
   assert.equal(upstream.searchParams.has('max_age'),false,'Google max_age is not a supported freshness control');
   assert.notEqual(upstream.searchParams.get('prompt'),'login','A claims request does not force Google reauthentication');
   const googleCode=adapters.issueGoogleCode(upstream.searchParams.get('nonce'),{},upstream.searchParams.get('code_challenge'),{authorization:upstream,authTimeAvailable:availability});
   return driver.input(started.actor,'google.callback',{state:upstream.searchParams.get('state'),code:googleCode,browserBinding:request.browserBinding});
  }
  async function completeConsent(started,request,consent){
   assert.equal(consent.body.view,'consent',JSON.stringify(consent));
   const response=await driver.input(started.actor,'consent.submit',{csrf:consent.body.csrf,approve:true,browserBinding:request.browserBinding});
   assert.equal(response.status,302,JSON.stringify(response));return response;
  }
  async function identityFromCode(client,request,response){
   const code=authorizationURL(response).searchParams.get('code');assert.ok(code,'No code was issued');
   const tokens=(await driver.start('token',{grant_type:'authorization_code',client_id:client.client_id,redirect_uri:request.redirect_uri,code,code_verifier:'v'.repeat(43),resource:driver.cfg.resource})).response;
   assert.equal(tokens.status,200,JSON.stringify(tokens));const identity=await adapters.verifyJWT('corpo',tokens.body.id_token);assert.equal(identity.valid,true);return identity.claims;
  }
  const requestFor=(client,extra={})=>({client_id:client.client_id,redirect_uri:base.redirect_uris[0],response_type:'code',scope:'openid',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',flow:random(),browserBinding:random(),...extra});
  for(const value of [-1,0.1,Number.MAX_SAFE_INTEGER+1,'60',null])await denied({default_max_age:value});
  check('Registration rejects default maximum ages authorization cannot accept',true);
  for(const value of [0,31536000,31536001,Number.MAX_SAFE_INTEGER]){
   const registered=await register({default_max_age:value});assert.equal(registered.status,201);
   const request=requestFor(registered.body),started=await driver.start('authorize',request);
   const consent=await ageCallback(started,request,true),response=await completeConsent(started,request,consent);
   assert.equal((await identityFromCode(registered.body,request,response)).auth_time,adapters.googleAuthTime);
  }
  check('Accepted default maximum ages request and verify the essential provider claim',true);
  const defaultAge=await register({default_max_age:0}),previousProviderTime=adapters.googleAuthTime;
  adapters.googleAuthTime=adapters.time-30;
  const overrideRequest=requestFor(defaultAge.body,{max_age:'600'}),override=await driver.start('authorize',overrideRequest);
  const overrideConsent=await ageCallback(override,overrideRequest,true),overrideResponse=await completeConsent(override,overrideRequest,overrideConsent);
  const overriddenIdentity=await identityFromCode(defaultAge.body,overrideRequest,overrideResponse);
  check('Explicit max_age overrides the registered default',overriddenIdentity.auth_time===adapters.googleAuthTime);
  adapters.googleAuthTime=previousProviderTime;
  const shortAge=await register({default_max_age:1}),binding=random(),sessionRequest=requestFor(shortAge.body,{browserBinding:binding});
  const first=await driver.start('authorize',sessionRequest),firstConsent=await ageCallback(first,sessionRequest,true);
  await completeConsent(first,sessionRequest,firstConsent);
  adapters.time+=5;
  const staleRequest={...sessionRequest,flow:random()},stale=await driver.start('authorize',staleRequest),staleResponse=await ageCallback(stale,staleRequest,true);
  check('Registered default_max_age rejects stale provider proof instead of inventing reauthentication',isAuthorizationNavigation(staleResponse)&&authorizationURL(staleResponse).searchParams.get('error')==='login_required'&&!authorizationURL(staleResponse).searchParams.has('code'));
  const reusable=await driver.start('authorize',{...sessionRequest,flow:random(),max_age:'600'});
  check('An explicit larger max_age permits session reuse despite the shorter default',isAuthorizationNavigation(reusable.response)&&authorizationURL(reusable.response).origin==='https://rp.example'&&authorizationURL(reusable.response).searchParams.has('code'));
  const unavailable=await register({default_max_age:30}),unavailableRequest=requestFor(unavailable.body),unavailableStart=await driver.start('authorize',unavailableRequest);
  const unavailableResponse=await ageCallback(unavailableStart,unavailableRequest,false);
  check('Registered age defaults fail with login_required when provider time is unavailable',isAuthorizationNavigation(unavailableResponse)&&authorizationURL(unavailableResponse).searchParams.get('error')==='login_required');
  const ordinary=await register(),ordinaryRequest=requestFor(ordinary.body),ordinaryStart=await driver.start('authorize',ordinaryRequest),ordinaryGoogle=authorizationURL(ordinaryStart.response);
  assert.equal(ordinaryGoogle.searchParams.has('claims'),false);
  const ordinaryCode=adapters.issueGoogleCode(ordinaryGoogle.searchParams.get('nonce'),{},ordinaryGoogle.searchParams.get('code_challenge'),{authorization:ordinaryGoogle});
  const ordinaryConsent=await driver.input(ordinaryStart.actor,'google.callback',{state:ordinaryGoogle.searchParams.get('state'),code:ordinaryCode,browserBinding:ordinaryRequest.browserBinding});
  const ordinaryResponse=await completeConsent(ordinaryStart,ordinaryRequest,ordinaryConsent),ordinaryIdentity=await identityFromCode(ordinary.body,ordinaryRequest,ordinaryResponse);
  const ordinaryRecord=(await adapters.perform('urn:corpo:store','get',{namespace:'sessions',key:ordinaryRequest.browserBinding},'test-inspection'))[1].value;
  check('Unverified ordinary sessions use a local lifetime without inventing provider time',ordinaryIdentity.auth_time===undefined&&ordinaryRecord.auth_time===null&&ordinaryRecord.auth_time_verified===false&&ordinaryRecord.expires===ordinaryRecord.created_at+3600);
  const ordinaryReuse=await driver.start('authorize',{...ordinaryRequest,flow:random(),prompt:'none'});
  check('Ordinary session reuse succeeds without provider authentication time',isAuthorizationNavigation(ordinaryReuse.response)&&authorizationURL(ordinaryReuse.response).origin==='https://rp.example'&&authorizationURL(ordinaryReuse.response).searchParams.has('code'));

  for(const profile of ['oauth21','oidc-dynamic']){
   for(const jwks of [null,[], 'not-an-object',{}, {keys:null},{keys:{}},{keys:'not-an-array'},{keys:[null]},{keys:[[]]}])await denied({jwks},'invalid_client_metadata',profile);
   for(const member of ['d','p','q','dp','dq','qi','oth','k'])await denied({jwks:{keys:[{...key,[member]:member==='oth'?[]:'AQAB'}]}},'invalid_client_metadata',profile);
   await denied({jwks:{keys:[{kty:'oct',k:'c2VjcmV0'}]}},'invalid_client_metadata',profile);
   for(const malformed of [{n:''},{n:'AQ='},{n:'AQ+'},{n:'A'},{n:'AAE'},{n:'AR'},{e:''},{e:'AQ='},{e:'A'},{e:'AAB'}])await denied({jwks:{keys:[{...key,...malformed}]}},'invalid_client_metadata',profile);
   for(const malformed of [{use:'bad'},{use:'sig',key_ops:['encrypt']},{use:'enc',key_ops:['verify']},{key_ops:['verify','verify']},{key_ops:'verify'},{key_ops:[3]},{kid:4},{alg:4}])await denied({jwks:{keys:[{...key,...malformed}]}},'invalid_client_metadata',profile);
   await denied({jwks:{keys:[key,{...key}]}},'invalid_client_metadata',profile);
   await denied({jwks:{keys:[key]},jwks_uri:'https://rp.example/keys.json'},'invalid_client_metadata',profile);
   // Both profiles understand public JWKS registration metadata. Only Dynamic
   // supports the separate Request Object signing preference.
   const accepted=await register({jwks:{keys:[key]},...(profile==='oidc-dynamic'?{request_object_signing_alg:'RS256'}:{})},profile);
   assert.equal(accepted.status,201,profile+' public JWKS registration');assert.deepEqual(accepted.body.jwks,{keys:[key]});
   const stored=(await adapters.perform('urn:corpo:store','get',{namespace:'clients',key:accepted.body.client_id},'public-jwks-registration-inspection'))[1];assert.equal(stored.found,true);assert.deepEqual(stored.value.jwks,accepted.body.jwks);
   if(profile==='oauth21')assert.equal(Object.hasOwn(accepted.body,'request_object_signing_alg'),false);
   jwksResults.push({engine,profile});
  }
  check('Registration validates the JWK Set object and keys array shape on both profiles',true);
  check('Registration rejects every private RSA member and symmetric keys',true);
  check('Registration requires canonical positive public RSA integers',true);
  check('Registration rejects ambiguous or inconsistent JWK operation metadata',true);
  check('Registration rejects simultaneous embedded and referenced key sets',true);
  check('Registration accepts and returns public RSA verification metadata',true);

  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing declared registration assertion '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared registration assertion '+name);
  results.push({engine,profile:suiteProfile,checks});console.log(engine+'/'+suiteProfile+': '+checks.length+' registration compliance checks passed');
 }finally{await host.close();adapters.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during focused registration validation; rerun');
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
const unicodeCase=cases.find(c=>c.id==='registration-unicode-no-normalization');assert.ok(unicodeCase);
const jwksCase=cases.find(c=>c.id==='registration-public-jwks-validation');assert.ok(jwksCase);
const descriptionCase=cases.find(c=>c.id==='registration-error-description-ascii');assert.ok(descriptionCase);
const exactProfileCases=new Set([unicodeCase,jwksCase,descriptionCase]);
const render=(engine,c,profile)=>'<t:result scenario="'+c.id+'" engine="'+engine+'"'+(profile?' profile="'+profile+'"':'')+' status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>';
writeFileSync('evidence/registration-compliance.xml','<t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(row=>cases.filter(c=>!exactProfileCases.has(c)).map(c=>render(row.engine,c,row.profile))).join('')+unicodeResults.map(row=>render(row.engine,unicodeCase,row.profile)).join('')+jwksResults.map(row=>render(row.engine,jwksCase,row.profile)).join('')+descriptionResults.map(row=>render(row.engine,descriptionCase,row.profile)).join('')+'</t:results>');
