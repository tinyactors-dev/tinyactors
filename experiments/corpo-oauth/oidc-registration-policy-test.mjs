import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation,signInFirst,startAfterSignIn} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {createPrivateKey,createPublicKey,sign} from 'node:crypto';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,hash,b64,NOW} from './testing/deterministic-adapters.mjs';
import {config,Scenario,createTestEntropy} from './testing/scenario-config.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/oidc-registration-policy.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const [engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),entropy=createTestEntropy('oidc-reg/'+engine),checks=[];d.cfg=config(undefined,undefined,'oidc-dynamic');
 const check=(name,condition)=>{assert.ok(condition,engine+': '+name);checks.push(name)};
 const register=async metadata=>(await d.start('register',{redirect_uris:['https://rp.example/cb'],...metadata})).response;
 const request=(client,extra={})=>({client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'openid mcp:read',nonce:entropy(),state:entropy(),flow:entropy(),browserBinding:entropy(),code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',prompt:'consent',...extra});
 async function authorize(client,{proof=true}={}){
  const req=request(client),first=await d.start('authorize',req),google=authorizationURL(first.response);
  const code=a.issueGoogleCode(google.searchParams.get('nonce'),{},google.searchParams.get('code_challenge'),{authorization:google,authTimeAvailable:proof});
  let response=await d.input(first.actor,'google.callback',{state:google.searchParams.get('state'),code,browserBinding:req.browserBinding});
  if(response.body?.view!=='consent')return{response,google};
  response=await d.input(first.actor,'consent.submit',{csrf:response.body.csrf,approve:true,browserBinding:req.browserBinding});
  const grant=authorizationURL(response).searchParams.get('code');
  const token=(await d.start('token',{grant_type:'authorization_code',client_id:client.client_id,...(client.token_endpoint_auth_method==='none'?{}:{authMethod:client.token_endpoint_auth_method,client_secret:client.client_secret}),redirect_uri:client.redirect_uris[0],code:grant,code_verifier:'v'.repeat(43)})).response;
  return{response:token,google,identity:token.body.id_token?await a.verifyJWT('corpo',token.body.id_token):null};
 }
 try{
  const defaults=await register({});assert.equal(defaults.status,201);
  check('Omitted metadata uses web code Basic defaults',defaults.body.application_type==='web'&&JSON.stringify(defaults.body.grant_types)==='["authorization_code"]'&&JSON.stringify(defaults.body.response_types)==='["code"]'&&defaults.body.token_endpoint_auth_method==='client_secret_basic');
  const invalid=[['subject pairwise',{subject_type:'pairwise'}],['ID signing none',{id_token_signed_response_alg:'none'}],['ID signing HS256',{id_token_signed_response_alg:'HS256'}],['ID JWE algorithm',{id_token_encrypted_response_alg:'RSA-OAEP'}],['ID JWE encryption',{id_token_encrypted_response_enc:'A128GCM'}],['UserInfo signed',{userinfo_signed_response_alg:'RS256'}],['UserInfo JWE algorithm',{userinfo_encrypted_response_alg:'RSA-OAEP'}],['UserInfo JWE encryption',{userinfo_encrypted_response_enc:'A128GCM'}],['private key client auth',{token_endpoint_auth_method:'private_key_jwt'}],['secret JWT client auth',{token_endpoint_auth_method:'client_secret_jwt'}],['unsupported sector',{sector_identifier_uri:'https://rp.example/sector.json'}],['time string',{require_auth_time:'true'}],['time number',{require_auth_time:1}],['negative default age',{default_max_age:-1}],['fractional default age',{default_max_age:0.5}],['unsupported default ACR',{default_acr_values:['high']}],['implicit without grant',{response_types:['id_token'],grant_types:['authorization_code']}],['code without grant',{response_types:['code'],grant_types:['implicit']}]];
  for(const[label,metadata]of invalid){const from=a.effects.length,before=a.records.size,r=await register(metadata);check('Invalid '+label+' metadata returns invalid_client_metadata',r.status===400&&r.body.error==='invalid_client_metadata');check('Invalid '+label+' aborts before credentials and store writes',a.records.size===before&&!a.effects.slice(from).some(e=>e.type==='urn:corpo:crypto'||e.type==='urn:corpo:store'))}
  const valid=await register({subject_type:'public',id_token_signed_response_alg:'RS256',token_endpoint_auth_method:'none',require_auth_time:false});assert.equal(valid.status,201);
  check('Supported public RS256 and boolean false are preserved',valid.body.subject_type==='public'&&valid.body.id_token_signed_response_alg==='RS256'&&valid.body.require_auth_time===false);
  const normal=await authorize(valid.body);check('Registered RS256 governs issued ID token',normal.response.status===200&&normal.identity.valid&&normal.identity.header.alg==='RS256');
  check('Boolean false does not fabricate an optional auth_time',!Object.hasOwn(normal.identity.claims,'auth_time'));
  const required=await register({require_auth_time:true,token_endpoint_auth_method:'none'});assert.equal(required.status,201);
  const missing=await authorize(required.body,{proof:false});check('Registered true requests essential provider authentication time',JSON.parse(missing.google.searchParams.get('claims')).id_token.auth_time.essential===true);
  check('Registered true cannot issue an ID token without verified time',isAuthorizationNavigation(missing.response)&&authorizationURL(missing.response).searchParams.get('error')==='login_required');
  const proven=await authorize(required.body);check('Registered true emits verified provider auth_time',proven.response.status===200&&proven.identity.valid&&proven.identity.claims.auth_time===NOW);
  const privateKey=createPrivateKey(unsafeFixtureKeys.rotation),jwk={...createPublicKey(privateKey).export({format:'jwk'}),kid:'rp-signing',alg:'RS256',use:'sig'};
  const signed=await register({request_object_signing_alg:'RS256',jwks:{keys:[jwk]},token_endpoint_auth_method:'none'});assert.equal(signed.status,201);
  const req=request(signed.body),claims={client_id:signed.body.client_id,response_type:'code',scope:'openid mcp:read',aud:d.cfg.issuer,iss:signed.body.client_id};
  const content=b64(JSON.stringify({alg:'RS256',kid:jwk.kid}))+'.'+b64(JSON.stringify(claims)),jwt=content+'.'+sign('RSA-SHA256',Buffer.from(content),privateKey).toString('base64url');
  const accepted=await d.start('authorize',{...req,request:jwt});check('Registered Request Object algorithm accepts a matching RS256 signature',isAuthorizationNavigation(accepted.response)&&authorizationURL(accepted.response).origin==='https://accounts.google.com'&&(await signInFirst(d,a,accepted,{...req,request:jwt})).body?.view==='consent');
  const unsigned=b64(JSON.stringify({alg:'none'}))+'.'+b64(JSON.stringify(claims))+'.';
  // Its error goes back to the client after the sign-in (docs/PLAN.md decision 12).
  const rejected=await startAfterSignIn(d,a,{...request(signed.body),request:unsigned});check('Registered Request Object algorithm rejects an unsigned downgrade',isAuthorizationNavigation(rejected.response)&&authorizationURL(rejected.response).searchParams.get('error')==='invalid_request_object');
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  results.push({engine,checks});console.log(engine+': '+checks.length+' deterministic OIDC registration policy checks passed');
 }finally{await h.close();a.close()}
}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/oidc-registration-policy.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="oidc-dynamic" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>');
