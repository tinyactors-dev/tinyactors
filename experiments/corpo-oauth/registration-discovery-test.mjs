// The optional members of discovery and of the protected resource's metadata,
// the pages they point to, signed metadata, WebFinger and the client
// configuration endpoint over HTTP: the gateway (gateway.mjs) of an issuer on the
// complete profile beside issuers on strict profiles, in the lab's world on its
// WebCrypto processors. `node registration-discovery-test.mjs --declare` rewrites
// the scenario declarations from the checks (only when adding checks).
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
import {execFileSync,writeFileSync} from './testing/test-tools.mjs';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {hash,parts,importPublicJWK,verifySignature,importKeyPair,signJWT} from './lab/crypto.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {profiles as compatibilityCatalog} from './protocol/compatibility.generated.mjs';
import {sxmlPath} from './toolchain.mjs';
const tinyactors=await import(process.env.LAB_ENGINE==='wasm'?'@tinyactors/wasm':'@tinyactors/node');
const xmlFile='scenarios/registration-discovery.xml',declare=process.argv.includes('--declare');
const claimsOf={
 'discovery-documentation':['oidc-discovery-b0094','oidc-discovery-b0097','oidc-discovery-b0104','oidc-discovery-b0105','rfc8414-b0059','rfc8414-b0066','rfc8414-b0067','oidc-discovery-b0012'],
 'discovery-locales':['oidc-discovery-b0098','oidc-discovery-b0099','rfc8414-b0065','rfc7591-b0168'],
 'discovery-client-authentication':['oidc-discovery-b0093','rfc8414-b0058','rfc8414-b0070','rfc8414-b0074','rfc8414-b0077'],
 'discovery-cryptography':['oidc-discovery-b0084','oidc-discovery-b0085','oidc-discovery-b0086','oidc-discovery-b0087','oidc-discovery-b0088','oidc-discovery-b0090','oidc-discovery-b0091'],
 'signed-metadata':['rfc8414-b0085','rfc8414-b0086','rfc8414-b0087','rfc9728-b0065','rfc9728-b0066'],
 'resource-metadata':['rfc9728-b0060','rfc9728-b0061','rfc9728-b0062','rfc9728-b0063','rfc9728-b0064'],
 'webfinger':['oidc-discovery-b0032','oidc-discovery-b0033','oidc-discovery-b0034'],
 'client-configuration-http':['oidc-registration-b0108','oidc-registration-b0110','oidc-registration-b0113','oidc-registration-b0117','oidc-registration-b0119','oidc-registration-b0120'],
 'initial-access-token-http':['rfc7591-b0190'],
 'logo-display-http':['cimd-03-b0120','cimd-03-b0121'],
 'path-issuer':['oidc-discovery-b0115','rfc8414-b0101'],
 'assertion-http':['oauth21-17-b0148'],
};
let cases=[];
if(!declare){execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));}
const fingerprint=declare?'':execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
const world=new World({tinyactors,image});const checks=[];
const check=(id,name,condition)=>{assert.ok(condition,id+': '+name);checks.push({id,name})};
const header=(response,name)=>Object.entries(response.headers||{}).find(([key])=>key.toLowerCase()===name.toLowerCase())?.[1];
const get=(url,headers={})=>world.fetch(url,{method:'GET',from:'https://rp.lab',headers});
async function verified(jwt,issuer){
 const {chunks,header:h,claims,signature}=parts(jwt);const keys=(await get(issuer+'/jwks')).body.keys,key=keys.find(k=>k.kid===h.kid);
 return h.alg==='RS256'&&!!key&&await verifySignature(await importPublicJWK(key),chunks,signature)?claims:null;
}
try{
 const op=await world.provider('https://op.lab',{profile:'complete'}),dynamic=await world.provider('https://dynamic.lab',{profile:'oidc-dynamic'}),plain=await world.provider('https://plain.lab',{profile:'oauth21'});
 const full=(await get('https://op.lab/.well-known/openid-configuration')).body,oauthFull=(await get('https://op.lab/.well-known/oauth-authorization-server')).body;
 const strictOIDC=(await get('https://dynamic.lab/.well-known/openid-configuration')).body,strictOAuth=(await get('https://plain.lab/.well-known/oauth-authorization-server')).body;
 const unsigned=m=>{const {signed_metadata,...rest}=m;return rest};

 // ---- documentation, policy and terms (RFC 8414 2, OIDC Discovery 3) ----
 check('discovery-documentation','The complete issuer publishes service_documentation, op_policy_uri and op_tos_uri as its own pages',full.service_documentation==='https://op.lab/docs'&&full.op_policy_uri==='https://op.lab/policy'&&full.op_tos_uri==='https://op.lab/terms'&&oauthFull.op_policy_uri===full.op_policy_uri);
 const pages=await Promise.all(['/docs','/policy','/terms'].map(path=>get('https://op.lab'+path)));
 check('discovery-documentation','Each page is human-readable HTML served by the issuer',pages.every(p=>p.status===200&&/text\/html/.test(header(p,'content-type'))&&/<h1>/.test(p.body)));
 check('discovery-documentation','The documentation tells developers how to register clients',/\/register/.test(pages[0].body)&&/id="registration"/.test(pages[0].body));
 const developers=await get('https://op.lab/developers');
 check('discovery-documentation','The registration page shows the person registering a client the policy and terms URLs',developers.status===200&&developers.body.includes('href="https://op.lab/policy"')&&developers.body.includes('href="https://op.lab/terms"'));
 check('discovery-documentation','display_values_supported lists the display the provider renders: page',JSON.stringify(full.display_values_supported)==='["page"]');
 const missing=await Promise.all(['/docs','/policy','/terms','/developers'].map(path=>get('https://dynamic.lab'+path)));
 check('discovery-documentation','A strict issuer publishes none of them and serves no such pages',['service_documentation','op_policy_uri','op_tos_uri','display_values_supported'].every(n=>strictOIDC[n]===undefined&&strictOAuth[n]===undefined)&&missing.every(p=>p.status===404));
 check('discovery-documentation','Metadata values are literal JSON strings, never quoted',Object.values(unsigned(full)).flat().filter(v=>typeof v==='string').every(v=>!/^["'].*["']$/.test(v)));

 // ---- user interface languages ----
 check('discovery-locales','ui_locales_supported lists the languages of the issuer\'s pages, as BCP 47 tags',JSON.stringify(full.ui_locales_supported)==='["en","fr"]'&&strictOIDC.ui_locales_supported===undefined&&strictOAuth.ui_locales_supported===undefined);
 check('discovery-locales','claims_locales_supported lists the languages of Claim values as BCP 47 tags, the accounts\' default among them',Array.isArray(full.claims_locales_supported)&&full.claims_locales_supported.includes('en')&&full.claims_locales_supported.every(t=>/^[A-Za-z]{2,8}(-[A-Za-z0-9]{1,8})*$/.test(t))&&strictOIDC.claims_locales_supported===undefined);
 const frenchDocs=await get('https://op.lab/docs?ui_locales=fr');
 check('discovery-locales','A page asked for in French is in French',header(frenchDocs,'content-language')==='fr'&&/lang="fr"/.test(frenchDocs.body)&&/Enregistrement/.test(frenchDocs.body));
 const app=await world.fetch('https://op.lab/register',{method:'POST',from:'https://notes.lab',json:{client_name:'Notes','client_name#fr':'Carnet de notes',redirect_uris:['https://notes.lab/callback'],token_endpoint_auth_method:'none',scope:'mcp:read'}});
 const browse=async(name,locales)=>{const b=world.browser(name);await b.open('https://op.lab/authorize?'+new URLSearchParams({client_id:app.body.client_id,redirect_uri:'https://notes.lab/callback',response_type:'code',scope:'mcp:read',state:'s',code_challenge:await hash('v'.repeat(43)),code_challenge_method:'S256',...(locales?{ui_locales:locales}:{})}));await b.submit('Alice');return String(b.page.body)};
 const frenchConsent=await browse('claire','fr'),englishConsent=await browse('ann',null);
 check('discovery-locales','Consent asked for in French is in French and names the client by its French name',/lang="fr"/.test(frenchConsent)&&/Autoriser Carnet de notes\?/.test(frenchConsent)&&/>Refuser</.test(frenchConsent));
 check('discovery-locales','Without a language the page and the name are the untagged ones',/Allow Notes\?/.test(englishConsent)&&!/lang="fr"/.test(englishConsent));
 const pageDisplay=world.browser('dora');await pageDisplay.open('https://op.lab/authorize?'+new URLSearchParams({client_id:app.body.client_id,redirect_uri:'https://notes.lab/callback',response_type:'code',scope:'mcp:read',state:'s',code_challenge:await hash('v'.repeat(43)),code_challenge_method:'S256',display:'page'}));await pageDisplay.submit('Alice');
 check('discovery-documentation','An authorization request with the advertised display value page is served as a full page',/Allow Notes\?/.test(String(pageDisplay.page.body)));

 // ---- client authentication methods and their algorithms ----
 const endpoints=['token_endpoint','revocation_endpoint','introspection_endpoint'];
 check('discovery-client-authentication','Every endpoint that takes client authentication lists private_key_jwt and client_secret_jwt',endpoints.every(e=>full[e+'_auth_methods_supported'].includes('private_key_jwt')&&full[e+'_auth_methods_supported'].includes('client_secret_jwt')));
 check('discovery-client-authentication','With them, the signing algorithms are listed: RS256 among them, never none',endpoints.every(e=>Array.isArray(full[e+'_auth_signing_alg_values_supported'])&&full[e+'_auth_signing_alg_values_supported'].includes('RS256')&&!full[e+'_auth_signing_alg_values_supported'].includes('none')));
 check('discovery-client-authentication','A strict issuer lists neither the JWT methods nor their algorithms',[strictOIDC,strictOAuth].every(m=>endpoints.every(e=>!m[e+'_auth_methods_supported'].some(x=>/_jwt$/.test(x))&&m[e+'_auth_signing_alg_values_supported']===undefined)));
 const keyClient=await world.fetch('https://op.lab/register',{method:'POST',from:'https://jobs.lab',json:{grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_signing_alg:'RS256',jwks_uri:'https://jobs.lab/jwks.json'}});
 const hsAsRSA=await world.fetch('https://op.lab/register',{method:'POST',from:'https://jobs.lab',json:{grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_signing_alg:'HS256',jwks_uri:'https://jobs.lab/jwks.json'}});
 check('discovery-client-authentication','Registration accepts exactly the advertised methods and algorithms',keyClient.status===201&&hsAsRSA.status===400);

 // ---- optional cryptography (OIDC Discovery 3) ----
 const lists=['id_token_encryption_alg_values_supported','id_token_encryption_enc_values_supported','userinfo_signing_alg_values_supported','userinfo_encryption_alg_values_supported','userinfo_encryption_enc_values_supported','request_object_encryption_alg_values_supported','request_object_encryption_enc_values_supported'];
 check('discovery-cryptography','The complete issuer lists the algorithms of encrypted ID tokens, signed and encrypted UserInfo and encrypted Request Objects',lists.every(n=>Array.isArray(full[n])&&full[n].length>0)&&full.id_token_encryption_enc_values_supported.includes('A128CBC-HS256'));
 const register=json=>world.fetch('https://op.lab/register',{method:'POST',from:'https://rp.lab',json:{redirect_uris:['https://rp.lab/cb'],token_endpoint_auth_method:Object.values(json).includes('dir')?'client_secret_basic':'none',...json}});
 const accepted=[];
 for(const alg of full.id_token_encryption_alg_values_supported)for(const enc of full.id_token_encryption_enc_values_supported)accepted.push(await register({id_token_encrypted_response_alg:alg,id_token_encrypted_response_enc:enc}));
 for(const alg of full.userinfo_signing_alg_values_supported)accepted.push(await register({userinfo_signed_response_alg:alg}));
 for(const alg of full.userinfo_encryption_alg_values_supported)for(const enc of full.userinfo_encryption_enc_values_supported)accepted.push(await register({userinfo_encrypted_response_alg:alg,userinfo_encrypted_response_enc:enc}));
 for(const alg of full.request_object_encryption_alg_values_supported)for(const enc of full.request_object_encryption_enc_values_supported)accepted.push(await register({request_object_encryption_alg:alg,request_object_encryption_enc:enc}));
 const unlisted=[await register({id_token_encrypted_response_alg:'RSA1_5'}),await register({userinfo_signed_response_alg:'ES256'}),await register({request_object_encryption_alg:'RSA-OAEP-256',request_object_encryption_enc:'A192GCM'})];
 check('discovery-cryptography','Every advertised combination registers, and an unlisted one does not',accepted.every(r=>r.status===201)&&unlisted.every(r=>r.status===400));
 check('discovery-cryptography','Every key management and content encryption the provider uses is advertised: ECDH-ES and dir beside RSA-OAEP-256, A128GCM to A256CBC-HS512',['RSA-OAEP-256','ECDH-ES','dir'].every(alg=>full.id_token_encryption_alg_values_supported.includes(alg)&&full.userinfo_encryption_alg_values_supported.includes(alg))&&['A128CBC-HS256','A256CBC-HS512','A128GCM','A256GCM'].every(enc=>full.id_token_encryption_enc_values_supported.includes(enc))&&JSON.stringify(full.request_object_encryption_alg_values_supported)==='["RSA-OAEP-256"]'&&full.id_token_signing_alg_values_supported.includes('HS256'));
 check('discovery-cryptography','A strict issuer lists none of them',lists.every(n=>strictOIDC[n]===undefined&&strictOAuth[n]===undefined));

 // ---- signed metadata (RFC 8414 2.1, RFC 9728 2.2) ----
 const asClaims=await verified(full.signed_metadata,'https://op.lab');
 check('signed-metadata','The authorization server metadata carry signed_metadata, a JWT the issuer signed with a key of its JWK Set',typeof full.signed_metadata==='string'&&!!asClaims);
 check('signed-metadata','Its claims are the metadata values with an iss naming the issuer, and no signed_metadata claim',asClaims.iss==='https://op.lab'&&asClaims.signed_metadata===undefined&&Object.entries(unsigned(full)).every(([k,v])=>JSON.stringify(asClaims[k])===JSON.stringify(v)));
 const resource=(await get('https://op.lab/.well-known/oauth-protected-resource/mcp')).body,prClaims=await verified(resource.signed_metadata,'https://op.lab');
 check('signed-metadata','The protected resource metadata carry signed_metadata too, with an iss and the same values',!!prClaims&&prClaims.iss==='https://op.lab'&&prClaims.resource===resource.resource&&prClaims.signed_metadata===undefined&&JSON.stringify(prClaims.authorization_servers)===JSON.stringify(resource.authorization_servers));
 const strictResource=(await get('https://plain.lab/.well-known/oauth-protected-resource/mcp')).body;
 check('signed-metadata','A strict issuer publishes plain JSON only',strictOIDC.signed_metadata===undefined&&strictOAuth.signed_metadata===undefined&&strictResource.signed_metadata===undefined);

 // ---- protected resource metadata (RFC 9728 2, 2.1) ----
 check('resource-metadata','The resource publishes further optional parameters: its documentation, policy, terms and token binding',resource.resource_documentation==='https://op.lab/docs#resource'&&resource.resource_policy_uri==='https://op.lab/policy'&&resource.resource_tos_uri==='https://op.lab/terms'&&resource.dpop_bound_access_tokens_required===false);
 check('resource-metadata','Human-readable members carry language tags after #, beside an untagged instance',resource.resource_name==='Corpo MCP server'&&resource['resource_name#fr']==='Serveur MCP Corpo'&&resource['resource_name#en']==='Corpo MCP server'&&typeof resource['resource_documentation#fr']==='string');
 check('resource-metadata','A strict resource publishes its required members only',strictResource.resource_name===undefined&&strictResource.resource_documentation===undefined&&strictResource.resource==='https://plain.lab/mcp');

 // ---- WebFinger issuer discovery (OIDC Discovery 2) ----
 const issuerRel='http://openid.net/specs/connect/1.0/issuer';
 const finger=await get('https://op.lab/.well-known/webfinger?'+new URLSearchParams({resource:'acct:alice@op.lab',rel:issuerRel}),{origin:'https://spa.lab'});
 check('webfinger','The issuer is the href of a links element with the issuer rel',finger.status===200&&/application\/jrd\+json/.test(header(finger,'content-type'))&&finger.body.subject==='acct:alice@op.lab'&&finger.body.links.length===1&&finger.body.links[0].rel===issuerRel&&finger.body.links[0].href==='https://op.lab');
 check('webfinger','Browser clients may call it across origins (CORS)',header(finger,'access-control-allow-origin')==='*');
 const href=new URL(finger.body.links[0].href);
 check('webfinger','The issuer location is an https URI with a host and no query or fragment',href.protocol==='https:'&&!!href.host&&!href.search&&!href.hash&&!finger.body.links[0].href.includes('#'));
 const byURL=await get('https://op.lab/.well-known/webfinger?'+new URLSearchParams({resource:'https://op.lab/joe',rel:issuerRel})),foreign=await get('https://op.lab/.well-known/webfinger?'+new URLSearchParams({resource:'acct:alice@elsewhere.lab',rel:issuerRel}));
 check('webfinger','A URL of the host answers too; a resource of another host is not found',byURL.status===200&&byURL.body.links[0].href==='https://op.lab'&&foreign.status===404);
 const strictFinger=await get('https://dynamic.lab/.well-known/webfinger?'+new URLSearchParams({resource:'acct:alice@dynamic.lab',rel:issuerRel}));
 check('webfinger','A strict issuer has no WebFinger endpoint',strictFinger.status===404);

 // ---- the client configuration endpoint over HTTP (OIDC Registration 4) ----
 const managed=await world.fetch('https://op.lab/register',{method:'POST',from:'https://managed.lab',json:{client_name:'Managed',redirect_uris:['https://managed.lab/cb'],token_endpoint_auth_method:'client_secret_basic'}});
 const configurationURL=managed.body.registration_client_uri;
 check('client-configuration-http','The registration response gives the client configuration URL to use as given',managed.status===201&&configurationURL==='https://op.lab/register/'+managed.body.client_id);
 const read=await world.fetch(configurationURL,{method:'GET',from:'https://managed.lab',headers:{authorization:'Bearer '+managed.body.registration_access_token,origin:'https://managed-spa.lab'}});
 check('client-configuration-http','A GET with the token as a bearer token returns 200 application/json with the client\'s metadata',read.status===200&&/^application\/json/.test(header(read,'content-type'))&&read.body.client_id===managed.body.client_id&&read.body.client_name==='Managed'&&read.body.registration_client_uri===configurationURL);
 check('client-configuration-http','The endpoint supports CORS for browser-based clients',header(read,'access-control-allow-origin')==='*');
 const wrong=await world.fetch(configurationURL,{method:'GET',from:'https://managed.lab',headers:{authorization:'Bearer not-the-token'}}),ghost=await world.fetch('https://op.lab/register/client_ghost',{method:'GET',from:'https://managed.lab',headers:{authorization:'Bearer '+managed.body.registration_access_token}});
 check('client-configuration-http','An invalid token or an unknown client is 401 with a Bearer invalid_token challenge, never 404',wrong.status===401&&/Bearer .*error="invalid_token"/.test(header(wrong,'www-authenticate'))&&ghost.status===401);
 const plainManaged=await world.fetch('https://plain.lab/register',{method:'POST',from:'https://managed.lab',json:{redirect_uris:['https://managed.lab/cb']}});
 check('client-configuration-http','A strict issuer provisions no configuration endpoint',plainManaged.status===201&&plainManaged.body.registration_client_uri===undefined);

 // ---- an initial access token over HTTP (RFC 7591 3) ----
 const minted='partner-'+(await hash('onboarding')).slice(0,16);
 await op.processors.perform('urn:corpo:store','put',{namespace:'initial-access-tokens',key:await hash(minted),value:{expires:world.now()+3600}},'test');
 const admitted=await world.fetch('https://op.lab/register',{method:'POST',from:'https://partner.lab',headers:{authorization:'Bearer '+minted},json:{redirect_uris:['https://partner.lab/cb']}});
 const refusedToken=await world.fetch('https://op.lab/register',{method:'POST',from:'https://partner.lab',headers:{authorization:'Bearer guessed'},json:{redirect_uris:['https://partner.lab/cb']}});
 check('initial-access-token-http','The registration endpoint takes an initial access token as an OAuth bearer token',admitted.status===201&&refusedToken.status===401&&/error="invalid_token"/.test(header(refusedToken,'www-authenticate')));
 // ---- a client's logo, shown from the issuer's server (CIMD 03) ----
 const png='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==';
 let logoRequests=0;world.site('https://brand.lab',request=>{logoRequests++;return request.url.pathname==='/logo.png'?{status:200,headers:{'Content-Type':'image/png'},body:atob(png)}:{status:404,headers:{},body:''}});
 const branded=await world.fetch('https://op.lab/register',{method:'POST',from:'https://brand.lab',json:{client_name:'Branded',logo_uri:'https://brand.lab/logo.png',redirect_uris:['https://brand.lab/cb'],token_endpoint_auth_method:'none',scope:'mcp:read'}});
 const fetchedAtRegistration=logoRequests;
 const viewer=world.browser('vera');await viewer.open('https://op.lab/authorize?'+new URLSearchParams({client_id:branded.body.client_id,redirect_uri:'https://brand.lab/cb',response_type:'code',scope:'mcp:read',state:'s',code_challenge:await hash('v'.repeat(43)),code_challenge_method:'S256'}));await viewer.submit('Alice');
 const consentHTML=String(viewer.page.body),src=/<img src="([^"]+)"/.exec(consentHTML)?.[1];
 check('logo-display-http','The consent page shows the logo from the issuer\'s own server, under its content security policy',fetchedAtRegistration===1&&typeof src==='string'&&src.startsWith('https://op.lab/logos/')&&/img-src 'self'/.test(header(viewer.page,'content-security-policy')||'')&&logoRequests===1);
 const logo=await get(src);
 check('logo-display-http','The issuer serves the image with its media type, not sniffed',logo.status===200&&header(logo,'content-type')==='image/png'&&header(logo,'x-content-type-options')==='nosniff');
 // ---- an issuer with a path (RFC 8414 3.1, OIDC Discovery 4.1) ----
 // The URLs a client forms from an issuer identifier, as the specifications say.
 const oauthURL=issuer=>{const u=new URL(issuer),path=u.pathname.replace(/\/$/,'');return u.origin+'/.well-known/oauth-authorization-server'+(path==='/'?'':path)};
 const openidURL=issuer=>issuer.replace(/\/$/,'')+'/.well-known/openid-configuration';
 await world.provider('https://tenants.lab',{profile:'complete',issuer:'https://tenants.lab/acme'});
 await world.provider('https://slashed.lab',{profile:'complete',issuer:'https://slashed.lab/team/'});
 const acmeOAuth=await get(oauthURL('https://tenants.lab/acme')),acmeOpenID=await get(openidURL('https://tenants.lab/acme'));
 check('path-issuer','The OAuth metadata of an issuer with a path is at the well-known URI inserted before the path',oauthURL('https://tenants.lab/acme')==='https://tenants.lab/.well-known/oauth-authorization-server/acme'&&acmeOAuth.status===200&&acmeOAuth.body.issuer==='https://tenants.lab/acme'&&acmeOAuth.body.token_endpoint==='https://tenants.lab/acme/token');
 check('path-issuer','The OpenID configuration of an issuer with a path is the path followed by /.well-known/openid-configuration',openidURL('https://tenants.lab/acme')==='https://tenants.lab/acme/.well-known/openid-configuration'&&acmeOpenID.status===200&&acmeOpenID.body.issuer==='https://tenants.lab/acme');
 const slashedOAuth=await get(oauthURL('https://slashed.lab/team/')),slashedOpenID=await get(openidURL('https://slashed.lab/team/'));
 check('path-issuer','A terminating slash of the issuer is removed before the well-known URI is formed',oauthURL('https://slashed.lab/team/')==='https://slashed.lab/.well-known/oauth-authorization-server/team'&&openidURL('https://slashed.lab/team/')==='https://slashed.lab/team/.well-known/openid-configuration'&&slashedOAuth.body.issuer==='https://slashed.lab/team/'&&slashedOpenID.body.issuer==='https://slashed.lab/team/');
 const tenantApp=await world.fetch(acmeOAuth.body.registration_endpoint,{method:'POST',from:'https://tenant-app.lab',json:{client_name:'Tenant app',redirect_uris:['https://tenant-app.lab/cb'],token_endpoint_auth_method:'none',scope:'mcp:read'}});
 let tenantCallback=null;world.site('https://tenant-app.lab',request=>{tenantCallback=request.url;return{status:200,headers:{'Content-Type':'text/plain'},body:'ok'}});
 const tenantUser=world.browser('tess');await tenantUser.open(acmeOAuth.body.authorization_endpoint+'?'+new URLSearchParams({client_id:tenantApp.body.client_id,redirect_uri:'https://tenant-app.lab/cb',response_type:'code',scope:'mcp:read',state:'t',code_challenge:await hash('v'.repeat(43)),code_challenge_method:'S256'}));await tenantUser.submit('Alice');await tenantUser.submit('Allow');
 const tenantToken=await world.fetch(acmeOAuth.body.token_endpoint,{method:'POST',from:'https://tenant-app.lab',form:{grant_type:'authorization_code',client_id:tenantApp.body.client_id,code:tenantCallback?.searchParams.get('code'),code_verifier:'v'.repeat(43),redirect_uri:'https://tenant-app.lab/cb'}});
 check('path-issuer','Its endpoints under the path serve an authorization end to end, the response naming the issuer with its path',tenantApp.status===201&&tenantCallback?.searchParams.get('iss')==='https://tenants.lab/acme'&&tenantToken.status===200&&typeof tenantToken.body.access_token==='string');
 // ---- JWT client authentication over HTTP, and the assertion audience (rfc7523bis) ----
 const legacyOverride={...compatibilityCatalog.find(p=>p.id==='legacy-assertion-audience')};
 await world.provider('https://jobs-as.lab',{profile:'complete',compatibility:[legacyOverride]});
 const jobKey=await importKeyPair(unsafeFixtureKeys.google),jobJWKS={keys:[{...jobKey.jwk,kid:'job-key',use:'sig'}]};
 const registerJob=name=>world.fetch('https://jobs-as.lab/register',{method:'POST',from:'https://jobs.lab',json:{client_name:name,grant_types:['client_credentials'],token_endpoint_auth_method:'private_key_jwt',jwks:jobJWKS,scope:'mcp:read'}}).then(r=>r.body);
 const modernJob=await registerJob('Modern job'),legacyJob=await registerJob('Core 9 job');
 Object.assign(legacyOverride,{enabled:true,selector:legacyJob.client_id});
 let serial=0;const assertionFor=async(client,aud)=>signJWT(jobKey.privateKey,{alg:'RS256',typ:'client-authentication+jwt',kid:'job-key'},{iss:client.client_id,sub:client.client_id,aud,exp:world.now()+300,iat:world.now(),jti:'http-'+(++serial)});
 const tokenOverHTTP=async(client,aud)=>world.fetch('https://jobs-as.lab/token',{method:'POST',from:'https://jobs.lab',form:{grant_type:'client_credentials',client_id:client.client_id,client_assertion_type:'urn:ietf:params:oauth:client-assertion-type:jwt-bearer',client_assertion:await assertionFor(client,aud),scope:'mcp:read'}});
 const modernOK=await tokenOverHTTP(modernJob,'https://jobs-as.lab'),modernEndpoint=await tokenOverHTTP(modernJob,'https://jobs-as.lab/token');
 check('assertion-http','Over HTTP the token endpoint takes client_assertion and client_assertion_type, and requires the issuer as the sole audience',modernOK.status===200&&typeof modernOK.body.access_token==='string'&&modernEndpoint.status===400&&modernEndpoint.body.error==='invalid_client');
 const legacyEndpoint=await tokenOverHTTP(legacyJob,'https://jobs-as.lab/token');
 check('assertion-http','The legacy client named by the compatibility profile keeps the token endpoint audience',legacyEndpoint.status===200);
}finally{await world.close()}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
if(declare){
 const ids=[...new Set(checks.map(k=>k.id))];
 writeFileSync(xmlFile,'<?xml version=\'1.0\' encoding=\'utf-8\'?>\n<t:feature-suite xmlns:h="http://www.w3.org/1999/xhtml" xmlns:t="urn:corpo:tests" profile="complete" version="1">\n'+ids.map(id=>'  <t:scenario xml:id="'+id+'">\n    <h:section>\n'+(claimsOf[id]||[]).map(c=>'      <h:a rel="specification" href="../claims/registry.xml#'+c+'">'+c+'</h:a>\n').join('')+'    </h:section>\n'+checks.filter(k=>k.id===id).map(k=>'    <t:check name="'+esc(k.name)+'" />\n').join('')+'  </t:scenario>\n').join('')+'</t:feature-suite>\n');
 console.log('declared',ids.length,'scenarios in',xmlFile);
}else{
 for(const c of cases)for(const name of c.checks)assert.ok(checks.some(k=>k.id===c.id&&k.name===name),'Undischarged XML check '+c.id+': '+name);
 for(const k of checks)assert.ok(cases.some(c=>c.id===k.id&&c.checks.includes(k.name)),'Undeclared assertion '+k.id+': '+k.name);
 const engine=process.env.LAB_ENGINE==='wasm'?'tinyactors-wasm':'tinyactors-embedded';
 // The WebAssembly run checks the same behaviour; the evidence is the embedded run's.
 if(process.env.LAB_ENGINE!=='wasm')writeFileSync('evidence/registration-discovery.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
 console.log(engine+': '+checks.length+' discovery and registration HTTP checks passed');
}
