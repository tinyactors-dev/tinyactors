// OpenID Connect Core 5: the End-User's Claims an authorization releases, by scope
// value and by the claims request parameter, in languages and scripts, the address
// Claim, and the Claims of other Claims Providers (aggregated and distributed).
// On the complete profile, and off on profiles that do not offer them.
// Deterministic processors, embedded TinyActors.
import {actorRuntimes,execFileSync,writeFileSync} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {oidcKit,evidence,settleChecks} from './testing/oidc-kit.mjs';
import {providerMetadata} from './gateway.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/oidc-claims.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const without=(cfg,feature)=>({...cfg,features:{...cfg.features,optional:cfg.features.optional.filter(f=>f!==feature)}});
const jane={language:'en',claims:{name:'Jane Doe','name#ja-Kana-JP':'ジェーン・ドウ','family_name#ja-Hani-JP':'道','given_name':'Jane','family_name':'Doe',email:'jane@example.com',email_verified:true,phone_number:'+1 555 0100',phone_number_verified:false,birthdate:'1990-01-01',updated_at:1795000000,
 address:{street_address:'1 Main Street\nApartment 2',locality:'Springfield',region:'IL',postal_code:'62701',country:'US'},'shoe_size':'42'}};

for(const [engine,Type] of actorRuntimes([['tinyactors-embedded',EmbeddedHost]])){
 const a=new DeterministicAdapters(),h=new Type(a),d=new Scenario(h,a),checks=[],random=createTestEntropy('oidc-claims/'+engine);
 const check=(name,condition)=>{assert.ok(condition,engine+': '+name);checks.push(name)};
 const complete={...config(undefined,undefined,'complete'),authenticationProcessor:'urn:corpo:authentication'},strict={...config(undefined,undefined,'oidc-dynamic'),authenticationProcessor:'urn:corpo:authentication'};
 d.cfg=complete;const kit=oidcKit(d,a,random);
 try{
  const client=await kit.register({client_name:'Claims RP',redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code','implicit','refresh_token'],response_types:['code','id_token','id_token token'],scope:'openid profile email address phone mcp:read'});

  // OIDC Core 5.4: scope values request Claims, from UserInfo when an access token is issued.
  const scoped=await kit.codeFlow(client,{scope:'openid profile email address phone'},{profile:jane});
  const info=await kit.userinfo(scoped.token.access_token);
  check('The profile scope releases the default profile Claims the End-User has from UserInfo',info.status===200&&info.body.name==='Jane Doe'&&info.body.given_name==='Jane'&&info.body.birthdate==='1990-01-01'&&info.body.updated_at===1795000000&&info.body.sub===scoped.idToken.sub);
  check('The email scope releases email and email_verified',info.body.email==='jane@example.com'&&info.body.email_verified===true);
  check('The address scope releases the address Claim',typeof info.body.address==='object'&&info.body.address.country==='US');
  check('The phone scope releases phone_number and phone_number_verified',info.body.phone_number==='+1 555 0100'&&info.body.phone_number_verified===false);
  check('With an access token, scope Claims are not put in the ID token',scoped.idToken.email===undefined&&scoped.idToken.name===undefined);
  check('A Claim that is not a Standard Claim is never released by scope',info.body.shoe_size===undefined);
  const implicit=await kit.authorize(client,{response_type:'id_token',scope:'openid profile email'},{profile:jane});
  const implicitClaims=await kit.verify(implicit.params.get('id_token'));
  check('With no access token, the scope Claims are returned in the ID token',implicitClaims.name==='Jane Doe'&&implicitClaims.email==='jane@example.com'&&implicitClaims.address===undefined);
  const narrow=await kit.codeFlow(client,{scope:'openid email'},{profile:jane}),narrowInfo=(await kit.userinfo(narrow.token.access_token)).body;
  check('Only the Claims of the requested scope values are released',narrowInfo.email==='jane@example.com'&&narrowInfo.name===undefined&&narrowInfo.phone_number===undefined);

  // OIDC Core 5.1.1: the address Claim.
  const components=narrowInfo&&info.body.address;
  check('Without a formatted address, one is composed from the components with newlines, the same address',components.formatted==='1 Main Street\nApartment 2\nSpringfield IL 62701\nUS'&&components.street_address==='1 Main Street\nApartment 2'&&components.locality==='Springfield');
  const privateAddress=await kit.codeFlow(client,{scope:'openid address'},{profile:{...jane,address_release:['region','country']}}),privateInfo=(await kit.userinfo(privateAddress.token.access_token)).body;
  check('The End-User may release only some address fields',JSON.stringify(privateInfo.address)===JSON.stringify({region:'IL',country:'US'}));
  const formatted=await kit.codeFlow(client,{scope:'openid address'},{profile:{claims:{address:{formatted:'Flat 3\r\n12 High St\r\nLondon'}}}}),formattedInfo=(await kit.userinfo(formatted.token.access_token)).body;
  check('A formatted address of several lines is returned as it is, CR LF or LF',formattedInfo.address.formatted==='Flat 3\r\n12 High St\r\nLondon'&&formattedInfo.address.street_address===undefined);

  // OIDC Core 5.5: the claims request parameter.
  const claimsParam=await kit.codeFlow(client,{scope:'openid',claims:JSON.stringify({id_token:{email:{essential:true},auth_time:{essential:true},shoe_size:null},userinfo:{phone_number:null,given_name:{essential:true}},extension_member:{anything:1}})},{profile:jane});
  check('Claims requested for the ID token are added to its default Claims',claimsParam.idToken.email==='jane@example.com'&&typeof claimsParam.idToken.iat==='number'&&claimsParam.idToken.nonce===claimsParam.req.nonce);
  check('An Essential auth_time request puts auth_time in the ID token',typeof claimsParam.idToken.auth_time==='number');
  const paramInfo=(await kit.userinfo(claimsParam.token.access_token)).body;
  check('Claims requested for UserInfo are added to those of the scope values',paramInfo.phone_number==='+1 555 0100'&&paramInfo.given_name==='Jane'&&paramInfo.email===undefined);
  check('Unknown members of the claims request, and unknown Claim names, are ignored',claimsParam.idToken.shoe_size===undefined&&claimsParam.response.status===302);
  const extraMember=await kit.codeFlow(client,{claims:JSON.stringify({userinfo:{email:{essential:true,purpose:'for receipts',x:[1]}}})},{profile:jane});
  check('Unknown members of an individual Claim request are ignored',(await kit.userinfo(extraMember.token.access_token)).body.email==='jane@example.com');
  for(const [label,claims] of [['a member value that is not null or an object',{userinfo:{email:'yes'}}],['an essential that is not a boolean',{id_token:{email:{essential:'true'}}}],['a value that is not a valid value for the Claim',{userinfo:{email_verified:{value:'yes'}}}],['values that are not valid values for the Claim',{userinfo:{updated_at:{values:['yesterday']}}}],['an empty values array',{userinfo:{email:{values:[]}}}]]){
   const bad=await kit.authorize(client,{claims:JSON.stringify(claims)});
   check('A claims request with '+label+' is invalid_request',bad.params?.get('error')==='invalid_request');
  }
  const missing=await kit.codeFlow(client,{claims:JSON.stringify({id_token:{middle_name:{essential:true}},userinfo:{nickname:{essential:true}}})},{profile:jane});
  check('An Essential Claim the End-User does not have is no error: it is not returned',missing.response.status===302&&missing.idToken.middle_name===undefined&&(await kit.userinfo(missing.token.access_token)).body.nickname===undefined);
  const valued=await kit.codeFlow(client,{claims:JSON.stringify({userinfo:{given_name:{value:'Jane'},family_name:{value:'Smith'},email:{values:['other@example.com','jane@example.com']},birthdate:{values:['2000-01-01']}}})},{profile:jane}),valuedInfo=(await kit.userinfo(valued.token.access_token)).body;
  check('A Claim requested with a value is returned when it is equal',valuedInfo.given_name==='Jane');
  check('A Claim whose value does not match the requested value is not returned',valuedInfo.family_name===undefined);
  check('A Claim requested with values is returned when it is one of them, and not otherwise',valuedInfo.email==='jane@example.com'&&valuedInfo.birthdate===undefined);
  const knownSub=valued.idToken.sub;
  const subMatch=await kit.codeFlow(client,{claims:JSON.stringify({id_token:{sub:{value:knownSub}}})},{profile:jane});
  check('A sub requested with the End-User\'s value authenticates',subMatch.idToken.sub===knownSub);
  const subMismatch=await kit.authorize(client,{claims:JSON.stringify({id_token:{sub:{value:'someone-else'}}})},{profile:jane});
  check('A sub requested with another value fails the authentication',subMismatch.params?.get('error')==='login_required'&&!subMismatch.params.get('code'));
  const subValues=await kit.authorize(client,{claims:JSON.stringify({userinfo:{sub:{values:['someone-else','another']}}})},{profile:jane});
  check('A sub requested with values none of which is the End-User\'s fails the authentication',subValues.params?.get('error')==='login_required');
  const idOnly=await kit.authorize(client,{response_type:'id_token',claims:JSON.stringify({userinfo:{email:null}})});
  check('The userinfo member with a response type that issues no access token is invalid_request',idOnly.params?.get('error')==='invalid_request');
  // OIDC Core 5.5.1.1: acr.
  const acrUnmet=await kit.authorize(client,{claims:JSON.stringify({id_token:{acr:{essential:true,values:['urn:mace:incommon:iap:silver']}}})});
  check('An Essential acr the provider cannot meet is a failed authentication',acrUnmet.params?.get('error')==='access_denied'&&!acrUnmet.params.get('code'));
  const acrMet=await kit.codeFlow(client,{claims:JSON.stringify({id_token:{acr:{essential:true,values:['urn:mace:incommon:iap:silver','0']}}})},{profile:jane});
  check('An Essential acr with a value the provider meets returns that acr',acrMet.idToken.acr==='0');
  const acrVoluntary=await kit.codeFlow(client,{claims:JSON.stringify({id_token:{acr:{values:['urn:mace:incommon:iap:silver']}}})},{profile:jane});
  check('A Voluntary acr the provider cannot meet does not fail the authentication',acrVoluntary.idToken.acr==='0');

  // OIDC Core 5.2 and 5.5.2: languages and scripts.
  const kana=await kit.codeFlow(client,{scope:'openid profile',claims_locales:'ja-Kana-JP'},{profile:jane}),kanaInfo=(await kit.userinfo(kana.token.access_token)).body;
  check('claims_locales selects the version of a human-readable Claim in that language and script, under its tagged name',kanaInfo['name#ja-Kana-JP']==='ジェーン・ドウ'&&kanaInfo.name===undefined);
  check('A Claim the End-User has in no requested language is returned with a language tag in its name',kanaInfo['given_name#en']==='Jane'&&kanaInfo.given_name===undefined);
  check('Claims that are not human-readable are not tagged',kanaInfo.birthdate==='1990-01-01');
  const tagged=await kit.codeFlow(client,{claims:JSON.stringify({userinfo:{'family_name#ja-hani-jp':null,'name#fr':null}})},{profile:jane}),taggedInfo=(await kit.userinfo(tagged.token.access_token)).body;
  check('A Claim requested by a language-tagged name is returned in that language, under its registered case',taggedInfo['family_name#ja-Hani-JP']==='道'&&taggedInfo['family_name#ja-hani-jp']===undefined);
  check('A Claim requested in a language the End-User does not have is not returned',taggedInfo['name#fr']===undefined&&taggedInfo.name===undefined);
  const french=await kit.codeFlow(client,{scope:'openid profile',claims_locales:'fr-CA fr'},{profile:jane}),frenchInfo=(await kit.userinfo(french.token.access_token)).body;
  check('Without a version in a requested language, the default version is returned under a name tagged with its language',frenchInfo['name#en']==='Jane Doe');
  const plain=await kit.codeFlow(client,{scope:'openid profile'},{profile:jane}),plainInfo=(await kit.userinfo(plain.token.access_token)).body;
  check('Without claims_locales, the default version is returned under the plain name',plainInfo.name==='Jane Doe'&&plainInfo['name#ja-Kana-JP']===undefined);
  d.cfg=without(complete,'claims-languages');
  const noLanguages=await kit.codeFlow(client,{scope:'openid profile',claims_locales:'ja-Kana-JP',claims:JSON.stringify({userinfo:{'family_name#ja-Hani-JP':null}})},{profile:jane}),noLanguagesInfo=(await kit.userinfo(noLanguages.token.access_token)).body;
  check('An issuer that does not offer Claims in languages returns the plain Claims only',noLanguagesInfo.name==='Jane Doe'&&noLanguagesInfo['name#ja-Kana-JP']===undefined&&noLanguagesInfo['family_name#ja-Hani-JP']===undefined);
  d.cfg=without(complete,'claims-parameter');
  const noParameter=await kit.codeFlow(client,{scope:'openid',claims:JSON.stringify({id_token:{email:null},userinfo:{phone_number:null}})},{profile:jane});
  check('An issuer that does not offer the claims parameter ignores it',noParameter.idToken.email===undefined&&(await kit.userinfo(noParameter.token.access_token)).body.phone_number===undefined);
  check('Discovery says whether the claims parameter is supported',providerMetadata(complete).claims_parameter_supported===true&&providerMetadata(without(complete,'claims-parameter')).claims_parameter_supported===false);
  d.cfg=strict;
  const strictClient=await kit.register({redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code']},strict);
  const strictFlow=await kit.codeFlow(strictClient,{scope:'openid profile email',claims:JSON.stringify({id_token:{email:null}})},{profile:jane}),strictInfo=(await kit.userinfo(strictFlow.token.access_token)).body;
  check('A profile without the Claims scopes and features releases the subject only',JSON.stringify(Object.keys(strictInfo))==='["sub"]'&&strictFlow.idToken.email===undefined);
  d.cfg=complete;

  // OIDC Core 5.6.2: Aggregated and Distributed Claims.
  const claimsProvider={...complete,issuer:'https://claims.example',resource:'https://claims.example/claims'};
  const sourceRecord=JSON.stringify(['claims-source','user-at-claims-provider']);
  a.records.set(sourceRecord,{version:1,value:{claims:{address:{country:'NL'},credit_score:650,payment_info:'Some Card'}}});
  const sourceToken=a.jwt('corpo',{iss:claimsProvider.issuer,sub:'user-at-claims-provider',aud:claimsProvider.resource,client_id:'corpo-op',scope:'openid claims',iat:a.now(),exp:a.now()+300,jti:'claims-family',sid:'claims-family'},'at+jwt');
  a.records.set(JSON.stringify(['families','claims-family']),{version:1,value:{revoked:false,client_id:'corpo-op',subject:'user-at-claims-provider'}});
  d.cfg=claimsProvider;
  const aggregatedJWT=(await d.start('claims-source',{bearer:sourceToken,claims:['address','credit_score']})).response;
  const aggregatedClaims=aggregatedJWT.status===200?await kit.verify(aggregatedJWT.body):{};
  check('A Claims Provider returns its Claims as a JWT',aggregatedJWT.status===200&&aggregatedJWT.headers['Content-Type']==='application/jwt'&&aggregatedClaims.credit_score===650&&aggregatedClaims.address.country==='NL');
  check('The Claims Provider\'s JWT has its Issuer Identifier as iss and no sub',aggregatedClaims.iss==='https://claims.example'&&aggregatedClaims.sub===undefined);
  check('The Claims Provider returns only the Claims it was asked for',aggregatedClaims.payment_info===undefined);
  const unauthorizedSource=(await d.start('claims-source',{bearer:'not-a-token'})).response;
  check('The Claims Provider\'s endpoint requires its access token (Bearer)',unauthorizedSource.status===401&&/^Bearer/.test(unauthorizedSource.headers['WWW-Authenticate']));
  d.cfg=complete;
  const withSources={...jane,sources:{src1:{JWT:aggregatedJWT.body,claims:['credit_score']},src2:{endpoint:'https://claims.example/claims',access_token:sourceToken,claims:['payment_info','shipping_address']}}};
  const aggregated=await kit.codeFlow(client,{scope:'openid email',claims:JSON.stringify({userinfo:{credit_score:null,payment_info:null,email:null}})},{profile:withSources}),aggregatedInfo=(await kit.userinfo(aggregated.token.access_token)).body;
  check('UserInfo references Claims held by other providers in _claim_names, keyed by source',aggregatedInfo._claim_names?.credit_score==='src1'&&aggregatedInfo._claim_names?.payment_info==='src2'&&aggregatedInfo.email==='jane@example.com');
  check('An aggregated source carries the Claims Provider\'s JWT',aggregatedInfo._claim_sources?.src1?.JWT===aggregatedJWT.body&&aggregatedInfo._claim_sources.src1.endpoint===undefined);
  check('A distributed source carries the endpoint and the access token to read it with',aggregatedInfo._claim_sources?.src2?.endpoint==='https://claims.example/claims'&&aggregatedInfo._claim_sources.src2.access_token===sourceToken);
  check('Claims a source holds that were not requested are omitted',aggregatedInfo._claim_names.shipping_address===undefined);
  d.cfg=without(complete,'aggregated-claims');
  const noSources=await kit.codeFlow(client,{scope:'openid email',claims:JSON.stringify({userinfo:{credit_score:null}})},{profile:withSources}),noSourcesInfo=(await kit.userinfo(noSources.token.access_token)).body;
  check('An issuer that does not offer Aggregated and Distributed Claims returns Normal Claims only',noSourcesInfo._claim_names===undefined&&noSourcesInfo._claim_sources===undefined&&noSourcesInfo.email==='jane@example.com');
  d.cfg=complete;

  settleChecks(cases,checks);
  results.push({engine,checks});console.log(engine+': '+checks.length+' OpenID Claims checks passed');
 }finally{await h.close();a.close()}
}
writeFileSync('evidence/oidc-claims.xml',evidence(cases,results,fingerprint));
