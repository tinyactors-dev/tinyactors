// The OpenID relying party (charts/oidc-rp.scxml), a Self-Issued OpenID Provider
// (charts/self-issued.scxml) and a Claims Provider (charts/claims-source.scxml) in
// the lab's world, beside the provider on the complete profile: the Hybrid Flow's
// validation, encrypted ID tokens, acr, Aggregated and Distributed Claims,
// third-party initiated login, and Self-Issued ID tokens, each also refused when
// it is not what the specification requires.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
import {createHash,generateKeyPairSync,sign} from 'node:crypto';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {LabProcessors} from './lab/processors.mjs';
import {ActorHost} from './lab/actor-host.mjs';
import {execFileSync,writeFileSync} from './testing/test-tools.mjs';
import {evidence,settleChecks} from './testing/oidc-kit.mjs';
import {generateEncryptionKey,publicPart} from './protocol/jose-encryption.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/oidc-rp.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const tinyactors=await import(process.env.LAB_ENGINE==='wasm'?'@tinyactors/wasm':'@tinyactors/node');
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
const datamodel=process.env.LAB_DATAMODEL||'native';
const world=new World({tinyactors,image,datamodel});
let current=null;const others=[];
const checks=[];const check=(name,value,detail='')=>{assert.ok(value,name+' '+detail);checks.push(name)};
const b64=value=>Buffer.from(value).toString('base64url');
const jws=(key,header,claims)=>{const input=b64(JSON.stringify(header))+'.'+b64(JSON.stringify(claims));return input+'.'+sign('RSA-SHA256',Buffer.from(input),key).toString('base64url')};
const thumbprint=jwk=>createHash('sha256').update(JSON.stringify({e:jwk.e,kty:'RSA',n:jwk.n})).digest('base64url');
const page=(response,cookie)=>({status:response.status,headers:{...response.headers,...(cookie?{'Set-Cookie':cookie}:{}),...(typeof response.body==='object'?{'Content-Type':'application/json'}:{})},body:typeof response.body==='object'?JSON.stringify(response.body):response.body});

/** A site whose sessions are actors of one chart; routes map a path to an event. */
async function chartSite(origin,chart,cfg,routes,{upstream=null,setup=()=>{}}={}) {
  const pending=new Map(),sessions=new Map();let counter=0;
  const processors=await LabProcessors.create({world,name:origin,hooks:{onResponse:response=>{const done=pending.get(response.requestId);if(done){pending.delete(response.requestId);done(response)}}},upstream});
  await setup(processors);
  const host=new ActorHost({tinyactors,image,processors,system:new URL(origin).hostname.replaceAll('.','-'),datamodel,observe:event=>world.trace({...event,party:origin})});
  const answer=async(actor,event,data)=>{const requestId=origin+'#'+(++counter);const reply=new Promise(resolve=>pending.set(requestId,resolve));await host.send(actor,event,{...data,requestId});await host.idle();return reply};
  world.site(origin,async request=>{
    const route=routes[request.url.pathname];if(!route)return {status:404,headers:{},body:'Not found'};
    const {event,data,fresh,fixed}=route(request);if(fixed)return fixed;
    let session=/(?:^|; )session=([^;]+)/.exec(request.headers.cookie||'')?.[1],actor=sessions.get(session),cookie=null;
    if(fresh||actor===undefined){if(!fresh&&event!=='authorize')return {status:401,headers:{},body:'No session'};session=processors.random();actor=await host.spawn(chart,{cfg});sessions.set(session,actor);cookie='session='+session+'; HttpOnly; Secure; SameSite=Lax; Path=/'}
    return page(await answer(actor,event,data),cookie);
  });
  return {processors,host};
}
const callbackParams=request=>{const fragment=request.url.hash.length>1;return {...Object.fromEntries(request.url.searchParams),...(fragment?Object.fromEntries(new URLSearchParams(request.url.hash.slice(1))):{}),_delivery:fragment?'fragment':'query'}};

try{
  // The End-User, with Claims and two Claims Providers that hold more about her.
  const alice=world.users.find(u=>u.subject==='alice');
  const op=await world.provider('https://op.lab',{profile:'complete'});
  const claimsProvider=await world.provider('https://claims.lab',{profile:'complete'});
  claimsProvider.processors.records.set(JSON.stringify(['claims-source','alice-at-claims']),{version:1,value:{claims:{credit_score:720,payment_info:'Visa ending 4242',address:{country:'NL'}}}});
  claimsProvider.processors.records.set(JSON.stringify(['families','claims-grant']),{version:1,value:{revoked:false,client_id:'op.lab',subject:'alice-at-claims'}});
  const claimsToken=await claimsProvider.processors.sign({iss:'https://claims.lab',sub:'alice-at-claims',aud:'https://claims.lab/mcp',client_id:'op.lab',scope:'openid',iat:world.now(),exp:world.now()+3600,jti:'claims-grant',sid:'claims-grant'},'at+jwt');
  const aggregatedJWT=await claimsProvider.processors.sign({iss:'https://claims.lab',iat:world.now(),credit_score:720});
  alice.profile={claims:{name:'Alice Liddell',email:'alice@example.com',email_verified:true},sources:{src1:{JWT:aggregatedJWT,claims:['credit_score']},src2:{endpoint:'https://claims.lab/claims',access_token:claimsToken,claims:['payment_info','shipping_address']}}};

  // The relying party, registered at the provider for the Hybrid Flow; its
  // encryption metadata is written to its record as a registration stores it.
  const rp='https://rp.lab',rpKey=await generateEncryptionKey('RSA');
  const registered=await world.fetch(op.origin+'/register',{method:'POST',from:rp,json:{client_name:'Hybrid RP',redirect_uris:[rp+'/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code','implicit'],response_types:['code','code id_token','code id_token token'],scope:'openid profile email mcp:read'}});
  assert.equal(registered.status,201,JSON.stringify(registered.body));
  const clientId=registered.body.client_id,clientRecord=()=>op.processors.records.get(JSON.stringify(['clients',clientId]));
  const base={origin:rp,issuer:op.origin,authorization:op.origin+'/authorize',token:op.origin+'/token',userinfo:op.origin+'/userinfo',jwks:op.origin+'/jwks',clientId,redirectUri:rp+'/callback',responseType:'code id_token',scope:'openid profile email',claims:null,acrValues:null,acceptableAcr:null,decryptKeyRef:null,expectEncrypted:false,knownIssuers:[op.origin],selfIssued:{authorization:'https://self-issued.me/authorize',registration:{client_name:'Hybrid RP',logo_uri:rp+'/logo.png'}}};
  const routes={'/login':request=>({event:'login',data:request.url.searchParams.get('hint')?{hint:request.url.searchParams.get('hint')}:{},fresh:!request.url.searchParams.get('hint')}),'/siop':()=>({event:'siop',data:{},fresh:true}),
   '/initiate':request=>({event:'initiate',data:{params:request.method==='POST'?Object.fromEntries(new URLSearchParams(request.body)):Object.fromEntries(request.url.searchParams)},fresh:true}),'/callback':request=>({event:'callback',data:{params:callbackParams(request)}}),'/dashboard':()=>({fixed:{status:200,headers:{},body:'dashboard'}})};
  // The site at rp.lab runs one configuration at a time (the registered client is
  // the same): each configuration gets a fresh site, its own processors and store.
  const rpSite=async cfg=>{if(current)await current.host.close();current=await chartSite(rp,'oidc-rp',cfg,routes,{upstream:{issuer:op.origin,jwks:op.origin+'/jwks',credential:null},setup:processors=>processors.encryptionKeys.set('rp','rp-enc-1',rpKey.privateJwk)});return current};
  await rpSite(base);
  const browser=world.browser('alice');
  async function through(target){
    await browser.open(target);
    for(let i=0;i<4;i++){
      if(/login\.lab\/sign-in/.test(browser.page.url))await browser.submit('Alice');
      else if(browser.forms().some(f=>f.buttons.some(b=>b.label==='Allow')))await browser.submit('Allow');
      else break;
    }
    return browser.page;
  }
  const body=p=>{try{return typeof p.body==='string'?JSON.parse(p.body):p.body}catch{return p.body}};

  // ---- The Hybrid Flow, validated by the relying party ----
  let signed=await through(rp+'/login');
  check('The relying party completes code id_token: the front channel\'s ID token, c_hash, the code exchanged',signed.status===200&&body(signed).view==='signed-in'&&body(signed).sub&&body(signed).claims.email==='alice@example.com',JSON.stringify(signed.body));
  const authorizeRequest=new URLSearchParams(world.events.filter(e=>e.kind==='request'&&e.to===op.origin&&e.path.startsWith('/authorize')).at(-1).path.split('?')[1]);
  check('The request carries the nonce the Hybrid Flow requires, PKCE and the response type',authorizeRequest.get('response_type')==='code id_token'&&authorizeRequest.get('nonce')?.length>20&&authorizeRequest.get('code_challenge_method')==='S256');
  check('The relying party exchanged the code at the Token Endpoint and validated its ID token too',world.events.some(e=>e.kind==='request'&&e.from===rp&&e.path==='/token'&&e.body?.grant_type==='authorization_code'));
  // Tamper with what comes back: a code swapped in, the response in the query, a missing ID token.
  const callbackTo=fn=>world.tamper(op.origin,{response:(request,response)=>{const location=response.headers?.Location;if(location?.startsWith(rp+'/callback'))response.headers.Location=fn(new URL(location)).href;return response}});
  let firstCode=null;
  let untamper=callbackTo(url=>{const p=new URLSearchParams(url.hash.slice(1));firstCode=p.get('code');return url});
  await through(rp+'/login');untamper();
  untamper=callbackTo(url=>{const p=new URLSearchParams(url.hash.slice(1));p.set('code',firstCode);url.hash=p.toString();return url});
  let refused=await through(rp+'/login');untamper();
  check('A code that is not the one the ID token\'s c_hash names is refused',refused.status===401&&/c_hash/.test(body(refused).error),JSON.stringify(refused.body));
  untamper=callbackTo(url=>{const p=url.hash.slice(1);url.hash='';url.search='?'+p;return url});
  refused=await through(rp+'/login');untamper();
  check('A Hybrid Flow response in the query is refused: it must come in the fragment',refused.status===401&&/fragment/.test(body(refused).error),JSON.stringify(refused.body));
  untamper=callbackTo(url=>{const p=new URLSearchParams(url.hash.slice(1));p.delete('id_token');url.hash=p.toString();return url});
  refused=await through(rp+'/login');untamper();
  check('A code id_token response without its ID token does not conform and is refused',refused.status===401&&/no ID token/.test(body(refused).error));
  untamper=callbackTo(url=>{const p=new URLSearchParams(url.hash.slice(1));p.set('state','another');url.hash=p.toString();return url});
  refused=await through(rp+'/login');untamper();
  check('A response for another state is not this session\'s',refused.status===400&&body(refused).error==='unknown_state');

  // code id_token token: at_hash.
  const withConfig=async(cfg,target='/login')=>{await rpSite(cfg);return through(rp+target)};
  signed=await withConfig({...base,responseType:'code id_token token'});
  check('code id_token token: the access token is checked against at_hash, then UserInfo is read',signed.status===200&&body(signed).claims.name==='Alice Liddell',JSON.stringify(signed.body));
  let swapped=null;untamper=callbackTo(url=>{const p=new URLSearchParams(url.hash.slice(1));swapped??=p.get('access_token');return url});
  await withConfig({...base,responseType:'code id_token token'});untamper();
  untamper=callbackTo(url=>{const p=new URLSearchParams(url.hash.slice(1));p.set('access_token',swapped);url.hash=p.toString();return url});
  refused=await withConfig({...base,responseType:'code id_token token'});untamper();
  check('An access token that does not match the ID token\'s at_hash is refused',refused.status===401&&/at_hash/.test(body(refused).error),JSON.stringify(refused.body));

  // OIDC Core 3.1.3.8: the Token Endpoint's at_hash (the complete profile includes it).
  signed=await withConfig({...base,responseType:'code'});
  check('A code flow ID token with at_hash: the client validates the access token with it',signed.status===200&&world.events.some(e=>e.kind==='effect'&&e.party===rp&&e.event==='oidc-hash'),JSON.stringify(signed.body));

  // OIDC Core 16.11: the Token Endpoint's ID token carries c_hash of the code it answers.
  const fixtureOP=(await import('node:crypto')).createPrivateKey(unsafeFixtureKeys.corpo);let bound=null;
  untamper=world.tamper(op.origin,{response:(request,response)=>{if(new URL(request.url).pathname==='/token'&&response.status===200){const tokenBody=JSON.parse(response.body),claims=JSON.parse(Buffer.from(tokenBody.id_token.split('.')[1],'base64url'));bound=claims.c_hash;tokenBody.id_token=jws(fixtureOP,{alg:'RS256',typ:'JWT',kid:'corpo-1'},{...claims,c_hash:'A'.repeat(22)});response.body=JSON.stringify(tokenBody)}return response}});
  refused=await withConfig({...base,responseType:'code'});untamper();
  check('The Token Endpoint\'s ID token names the code it answers in c_hash; an answer for another code is refused',typeof bound==='string'&&bound.length===22&&refused.status===401&&/another code/.test(body(refused).error),JSON.stringify(refused.body));
  // ---- acr: the client checks the asserted value is appropriate ----
  refused=await withConfig({...base,acrValues:'urn:example:gold',acceptableAcr:['urn:example:gold']});
  check('An ID token whose acr is not one the client finds appropriate is refused',refused.status===401&&/acr/.test(body(refused).error),JSON.stringify(refused.body));
  signed=await withConfig({...base,acrValues:'urn:example:gold 0',acceptableAcr:['urn:example:gold','0']});
  check('An appropriate acr is accepted',signed.status===200);

  // ---- Aggregated and Distributed Claims ----
  signed=await withConfig({...base,claims:JSON.stringify({userinfo:{credit_score:null,payment_info:null,shipping_address:null,email:null}})});
  const resolved=body(signed).claims||{};
  check('The client reads a distributed Claim from the Claims Provider\'s endpoint with its access token, and verifies the JWT',resolved.payment_info==='Visa ending 4242'&&world.events.some(e=>e.kind==='request'&&e.from===rp&&e.to==='https://claims.lab'&&e.path==='/claims'),JSON.stringify(signed.body));
  check('The client verifies an aggregated Claim\'s JWT with the Claims Provider\'s keys',resolved.credit_score===720&&world.events.some(e=>e.kind==='request'&&e.from===rp&&e.to==='https://claims.lab'&&e.path==='/jwks'));
  check('A Claim a source does not return is simply not returned: no error',signed.status===200&&resolved.shipping_address===undefined&&resolved._claim_names===undefined);
  const claimsCall=world.events.filter(e=>e.kind==='response'&&e.from==='https://claims.lab'&&e.to===rp).at(-1);
  check('The Claims Provider answers the distributed request',claimsCall?.status===200);

  // ---- Encrypted ID tokens at the relying party ----
  Object.assign(clientRecord().value,{jwks:{keys:[{...publicPart(rpKey.publicJwk),kid:'rp-enc-1',use:'enc'}]},id_token_encrypted_response_alg:'RSA-OAEP-256',id_token_encrypted_response_enc:'A128CBC-HS256'});
  signed=await withConfig({...base,decryptKeyRef:'rp',expectEncrypted:true});
  check('The client decrypts an encrypted ID token with the key it registered, then validates the signed token inside',signed.status===200&&world.events.some(e=>e.kind==='effect'&&e.party===rp&&e.event==='decrypt'),JSON.stringify(signed.body));
  let rehint=await through(rp+'/login?hint=plain');
  const hinted=new URLSearchParams(world.events.filter(e=>e.kind==='request'&&e.to===op.origin&&e.path.startsWith('/authorize')).at(-1).path.split('?')[1]).get('id_token_hint');
  check('To use an encrypted ID token as id_token_hint, the client sends the signed ID token inside it',hinted?.split('.').length===3&&rehint.status===200,JSON.stringify(rehint.body));
  rehint=await through(rp+'/login?hint=encrypted');
  const reencrypted=new URLSearchParams(world.events.filter(e=>e.kind==='request'&&e.to===op.origin&&e.path.startsWith('/authorize')).at(-1).path.split('?')[1]).get('id_token_hint');
  check('Or encrypts it again to the provider\'s published key, which the provider decrypts',reencrypted?.split('.').length===5&&rehint.status===200,JSON.stringify(rehint.body));
  delete clientRecord().value.id_token_encrypted_response_alg;
  refused=await withConfig({...base,decryptKeyRef:'rp',expectEncrypted:true});
  check('When encryption was registered and the ID token is not encrypted, the client rejects it',refused.status===401&&/not encrypted/.test(body(refused).error),JSON.stringify(refused.body));
  const providerKeys=await world.fetch(op.origin+'/jwks',{from:'test'});
  check('The provider\'s JWK Set publishes its decryption key and a max-age to fetch it again after a rotation',providerKeys.headers['Cache-Control']==='public, max-age=300'&&providerKeys.body.keys.some(k=>k.use==='enc'));

  // ---- Initiating login from a third party ----
  await withConfig({...base},'/login');
  let initiated=await through(rp+'/initiate?iss='+encodeURIComponent(op.origin)+'&login_hint=alice%40example.com&target_link_uri='+encodeURIComponent(rp+'/dashboard')+'&extension_parameter=ignored');
  const initiatedRequest=new URLSearchParams(world.events.filter(e=>e.kind==='request'&&e.to===op.origin&&e.path.startsWith('/authorize')).at(-1).path.split('?')[1]);
  check('A third party names the issuer: the client sends the End-User there',!!initiatedRequest.get('state')&&initiatedRequest.get('client_id')===clientId);
  check('The login_hint is passed on to the provider',initiatedRequest.get('login_hint')==='alice@example.com');
  check('After the login the client goes to the target_link_uri, a page of its own',initiated.url===rp+'/dashboard'&&initiated.body==='dashboard',initiated.url);
  check('Parameters the client does not understand are ignored',!initiatedRequest.has('extension_parameter'));
  await browser.open(rp+'/initiate',{method:'POST',form:{iss:op.origin,login_hint:'alice@example.com',target_link_uri:rp+'/dashboard'}});
  for(let i=0;i<4&&!/\/dashboard$/.test(browser.page.url);i++){if(/login\.lab\/sign-in/.test(browser.page.url))await browser.submit('Alice');else if(browser.forms().some(f=>f.buttons.some(b=>b.label==='Allow')))await browser.submit('Allow');else break}
  const posted=new URLSearchParams(world.events.filter(e=>e.kind==='request'&&e.to===op.origin&&e.path.startsWith('/authorize')).at(-1).path.split('?')[1]);
  check('The login initiation endpoint accepts POST as well as GET, with iss, login_hint and target_link_uri',browser.page.url===rp+'/dashboard'&&posted.get('login_hint')==='alice@example.com',browser.page.url);
  refused=await through(rp+'/initiate?iss='+encodeURIComponent('https://evil.lab'));
  check('An issuer the client does not know is refused',refused.status===400&&body(refused).view==='refused');
  refused=await through(rp+'/initiate?iss='+encodeURIComponent('http://op.lab'));
  check('An issuer that is not an https URL is refused',refused.status===400);
  refused=await through(rp+'/initiate?iss='+encodeURIComponent(op.origin)+'&target_link_uri='+encodeURIComponent('https://evil.lab/phish'));
  check('A target_link_uri on another site is refused: no open redirector',refused.status===400&&/target_link_uri/.test(body(refused).error));
  check('The login pages cannot be framed by a third party',refused.headers['X-Frame-Options']==='DENY'&&/frame-ancestors 'none'/.test(refused.headers['Content-Security-Policy'])&&initiated.status===200);

  // ---- A Self-Issued OpenID Provider ----
  const device={claims:{name:'Alice on her phone',email:'alice@phone.example',email_verified:false}};
  others.push(await chartSite('https://self-issued.me','self-issued',{profile:device},{
   '/authorize':request=>({event:'authorize',data:{params:{...Object.fromEntries(request.url.searchParams),_length:request.url.href.length}},fresh:true}),
   '/share':()=>({event:'share',data:{}}),'/decline':()=>({event:'decline',data:{}})}));
  const siopPage=await through(rp+'/siop');
  check('The client sends a Self-Issued request: response_type id_token, its redirect_uri as client_id, its metadata in registration',/self-issued\.me\/authorize/.test(siopPage.url)&&new URL(siopPage.url).searchParams.get('response_type')==='id_token'&&new URL(siopPage.url).searchParams.get('client_id')===rp+'/callback'&&!new URL(siopPage.url).searchParams.has('redirect_uri')&&JSON.parse(new URL(siopPage.url).searchParams.get('registration')).client_name==='Hybrid RP');
  check('The Self-Issued OP shows the client by the name its registration parameter gives',/Hybrid RP/.test(siopPage.body));
  const siopRequest=new URL(siopPage.url).searchParams;
  let shared=null;const unwatch=world.tamper(rp,{request:request=>{if(/\/callback#/.test(request.url))shared=new URLSearchParams(new URL(request.url).hash.slice(1)).get('id_token');return request}});
  signed=await browser.submit('Share');unwatch();
  const siopClaims=JSON.parse(Buffer.from(shared.split('.')[1],'base64url'));
  check('The Self-Issued ID token is validated and the End-User signed in',signed.status===200&&body(signed).mode==='siop'&&body(signed).sub===siopClaims.sub,JSON.stringify(signed.body));
  check('Its iss is https://self-issued.me and its aud the client\'s redirect_uri',siopClaims.iss==='https://self-issued.me'&&siopClaims.aud===rp+'/callback');
  check('sub_jwk is a bare public RSA key',siopClaims.sub_jwk.kty==='RSA'&&siopClaims.sub_jwk.d===undefined&&siopClaims.sub_jwk.x5c===undefined&&typeof siopClaims.sub_jwk.n==='string');
  check('sub is the base64url SHA-256 thumbprint of sub_jwk',siopClaims.sub===thumbprint(siopClaims.sub_jwk));
  check('All Claims returned are in the ID token, and no access token is returned',siopClaims.name==='Alice on her phone'&&siopClaims.email===undefined&&!world.events.some(e=>e.kind==='response'&&e.from==='https://self-issued.me'&&/access_token/.test(e.location||'')));
  check('The nonce of the request comes back in the Self-Issued ID token',siopClaims.nonce===siopRequest.get('nonce'));
  check('The client records the nonce, so a replay is refused',rpStore(world,'self-issued-nonces',siopClaims.nonce));
  // The Self-Issued OP's request validation.
  const siop='https://self-issued.me/authorize?';
  const siopQuery=extra=>new URLSearchParams({response_type:'id_token',client_id:rp+'/callback',scope:'openid profile',state:'s1',nonce:'n1',...extra}).toString();
  const fragmentOf=async target=>{const p=await browser.open(target);return {page:p,params:new URLSearchParams(new URL(p.url).hash.slice(1))}};
  let r=await fragmentOf(siop+siopQuery({scope:'profile'}));
  check('The scope must include openid',r.params.get('error')==='invalid_scope');
  r=await fragmentOf(siop+siopQuery({response_type:'code'}));
  check('The response_type must be id_token',r.params.get('error')==='unsupported_response_type');
  r=await fragmentOf(siop+siopQuery({client_id:'http://rp.example/cb'}));
  check('The client_id is the client\'s redirect URI, which must be https',r.page.status===400);
  r=await fragmentOf(siop+siopQuery({redirect_uri:rp+'/elsewhere'}));
  check('A redirect_uri, which is not required, must be the client_id',r.params.get('error')==='invalid_request');
  r=await fragmentOf(siop+siopQuery({padding:'x'.repeat(2100)}));
  check('A request URL longer than 2048 ASCII characters is refused',r.page.status===400);
  r=await fragmentOf(siop+siopQuery({registration:'[1,2]'}));
  check('A registration parameter that is not a JSON object is refused',r.params.get('error')==='invalid_registration');
  r=await fragmentOf(siop+siopQuery({}));
  check('Without a registration parameter the request still works: none of it is required',/Share your identity/.test(r.page.body));
  r=await fragmentOf(siop+siopQuery({id_token_hint:'a.b.c.d.e'}));
  check('An encrypted id_token_hint is refused: encrypting to a Self-Issued OP is not supported',r.params.get('error')==='invalid_request');
  r=await fragmentOf(siop+siopQuery({id_token_hint:shared}));
  check('An id_token_hint of this device\'s End-User is accepted',/Share your identity/.test(r.page.body));
  const objectClaims={client_id:rp+'/callback',response_type:'id_token',scope:'openid',state:'from-object',nonce:'n-object',claims:{id_token:{email:{essential:true}}}};
  await fragmentOf(siop+siopQuery({request:b64(JSON.stringify({alg:'none'}))+'.'+b64(JSON.stringify(objectClaims))+'.'}));
  r={page:await browser.submit('Share')};r.params=new URLSearchParams(new URL(r.page.url).hash.slice(1));
  const fromObject=JSON.parse(Buffer.from(new URLSearchParams(new URL(browser.history.findLast(u=>u.startsWith(rp+'/callback#'))).hash.slice(1)).get('id_token').split('.')[1],'base64url'));
  check('A Request Object by value is used, its parameters taking precedence',fromObject.nonce==='n-object');
  check('The claims parameter\'s Claims are returned in the ID token',fromObject.email==='alice@phone.example');
  r=await fragmentOf(siop+siopQuery({request:'a.b.c.d.e'}));
  check('An encrypted Request Object is refused by a Self-Issued OP',r.params.get('error')==='invalid_request');
  r=await fragmentOf(siop+siopQuery({extension:'ignored',display:'touch'}));
  check('Other parameters are ignored',/Share your identity/.test(r.page.body));

  // The client's validation of Self-Issued ID tokens, given tokens made here.
  const forged=generateKeyPairSync('rsa',{modulusLength:2048}),forgedJwk=forged.publicKey.export({format:'jwk'}),other=generateKeyPairSync('rsa',{modulusLength:2048});
  async function deliver(make){
    const start=await browser.open(rp+'/siop'),q=new URL(start.url).searchParams;
    const claims={iss:'https://self-issued.me',aud:rp+'/callback',sub:thumbprint(forgedJwk),sub_jwk:{kty:'RSA',n:forgedJwk.n,e:forgedJwk.e},nonce:q.get('nonce'),iat:world.now(),exp:world.now()+300};
    const token=make(claims,q);return body(await browser.open(rp+'/callback#'+new URLSearchParams({id_token:token,state:q.get('state')})));
  }
  let result=await deliver(claims=>jws(forged.privateKey,{alg:'RS256'},claims));
  check('A Self-Issued ID token signed with the key in its sub_jwk, whose sub is that key\'s thumbprint, is accepted',result.view==='signed-in'&&result.mode==='siop',JSON.stringify(result));
  result=await deliver(claims=>jws(forged.privateKey,{alg:'RS256'},{...claims,aud:'https://another.example/cb'}));
  check('A Self-Issued ID token whose aud is not the client\'s redirect_uri is refused',result.view==='failed'&&/another client/.test(result.error));
  result=await deliver(claims=>jws(forged.privateKey,{alg:'RS256'},{...claims,sub:'someone'}));
  check('A Self-Issued ID token whose sub is not the thumbprint of sub_jwk is refused',/thumbprint/.test(result.error));
  result=await deliver(claims=>jws(other.privateKey,{alg:'RS256'},claims));
  check('A Self-Issued ID token not signed by the key in sub_jwk is refused',/signature/.test(result.error));
  result=await deliver(claims=>b64(JSON.stringify({alg:'HS256'}))+'.'+b64(JSON.stringify(claims))+'.c2ln');
  check('A Self-Issued ID token not signed with RS256 is refused',/RS256/.test(result.error));
  result=await deliver(claims=>jws(forged.privateKey,{alg:'RS256'},{...claims,exp:world.now()-1}));
  check('An expired Self-Issued ID token is refused',/expired/.test(result.error));
  result=await deliver(claims=>jws(forged.privateKey,{alg:'RS256'},{...claims,nonce:'another'}));
  check('A Self-Issued ID token without the request\'s nonce is refused',/nonce/.test(result.error));
  result=await deliver(claims=>{rpRecords(world).set(JSON.stringify(['self-issued-nonces',claims.nonce]),{version:1,value:{}});return jws(forged.privateKey,{alg:'RS256'},claims)});
  check('A Self-Issued ID token whose nonce was seen before is refused as a replay',/replayed/.test(result.error));
  const opKey=(await import('node:crypto')).createPrivateKey(unsafeFixtureKeys.corpo);
  result=await deliver((claims,q)=>jws(opKey,{alg:'RS256',typ:'JWT',kid:'corpo-1'},{iss:op.origin,aud:clientId,sub:'alice-at-op',nonce:q.get('nonce'),iat:world.now(),exp:world.now()+300}));
  check('An ID token whose iss is not https://self-issued.me is validated as an OpenID Provider\'s',result.view==='signed-in'&&result.sub==='alice-at-op',JSON.stringify(result));
  result=await deliver((claims,q)=>jws(forged.privateKey,{alg:'RS256'},{...claims,iss:'https://evil.lab'}));
  check('and refused when it is not one from the provider the client uses',result.view==='failed'&&/issuer|signature/.test(result.error));

  settleChecks(cases,checks);
  console.log('lab: '+checks.length+' relying party, Self-Issued OP and Claims Provider checks passed');
}finally{await world.close();if(current)await current.host.close();for(const site of others)await site.host.close()}
writeFileSync('evidence/oidc-rp.xml',evidence(cases,[{engine:'tinyactors-embedded',checks}],fingerprint));

function rpRecords(){return current.processors.records}
function rpStore(world,namespace,key){return current.processors.records.has(JSON.stringify([namespace,key]))}
