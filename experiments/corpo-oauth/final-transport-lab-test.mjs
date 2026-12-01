// The final transport features in the lab's world (final-transport stream): an
// MCP agent that authenticates with private_key_jwt by the key of its Client ID
// Metadata Document (charts/mcp-client.scxml), mutual TLS with client
// certificates from the lab's root, and DPoP-bound access tokens through the
// gateway. Providers run the complete profile. Each check names its case of
// scenarios/final-transport-lab.xml.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
import {execFileSync,writeFileSync} from './testing/test-tools.mjs';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {mcpAgent} from './lab/agents.mjs';
import {importKeyPair,importPublicJWK,signJWT,parts,verifySignature,hash} from './lab/crypto.mjs';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
import {sxmlPath} from './toolchain.mjs';
const xmlFile='scenarios/final-transport-lab.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
const wasm=process.env.LAB_ENGINE==='wasm';
const tinyactors=await import(wasm?'@tinyactors/wasm':'@tinyactors/node');
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
const checks=[];
const check=(id,name,value,detail='')=>{assert.ok(value,id+': '+name+' '+detail);checks.push([id,name])};
async function story(name,fn){
  const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native'});
  try{await fn(world)}catch(error){console.error(world.events.filter(e=>['request','response','client-refused','tls-refused'].includes(e.kind)).slice(-30).map(e=>e.kind==='request'?'> '+e.from+' '+e.method+' '+e.to+e.path:e.kind==='response'?'< '+e.status+' '+(e.location||'')+' '+JSON.stringify(e.body||'').slice(0,200):e.kind+' '+e.reason).join('\n'));throw error}
  finally{await world.close()}
}
const body=page=>typeof page.body==='string'?page.body:JSON.stringify(page.body);
const decode=jwt=>{const [h,c]=jwt.split('.');return{header:JSON.parse(Buffer.from(h,'base64url')),claims:JSON.parse(Buffer.from(c,'base64url'))}};
const assertionType='urn:ietf:params:oauth:client-assertion-type:jwt-bearer';

// ---- An MCP agent with private_key_jwt and the JWKS of its metadata document ----
await story('mcp-private-key-jwt',async world=>{
  await world.provider('https://mcp.lab',{profile:'complete'});
  const agent=await mcpAgent(world,'https://keyed.lab',{kind:'web',name:'Keyed agent',cimd:true,privateKeyJwt:true});
  const documentURL='https://keyed.lab/oauth/client.json',published=(await world.fetch(documentURL,{from:'inspector'})).body;
  const key=published.jwks?.keys?.[0],providerKeys=(await world.fetch('https://mcp.lab/jwks',{from:'inspector'})).body.keys;
  const fixtures=await Promise.all(Object.entries(unsafeFixtureKeys).filter(([name])=>name!=='es256').map(async([,pem])=>(await importKeyPair(pem)).jwk.n));
  check('mcp-private-key-jwt','The agent\'s metadata document publishes a key made for the agent alone, unlike any key of the provider or the lab\'s fixtures, and names private_key_jwt as its only method',published.client_id===documentURL&&published.token_endpoint_auth_method==='private_key_jwt'&&JSON.stringify(published.token_endpoint_auth_methods_supported)==='["private_key_jwt"]'&&key?.kty==='RSA'&&!fixtures.includes(key.n)&&!providerKeys.some(k=>k.n===key.n),JSON.stringify(published));
  const carol=world.browser('carol');await carol.open('https://keyed.lab/start?resource=https://mcp.lab/mcp');await carol.submit('Alice');await carol.submit('Allow');
  const tokenRequests=world.events.filter(e=>e.kind==='request'&&e.from==='https://keyed.lab'&&e.to==='https://mcp.lab'&&e.path==='/token');
  const form=tokenRequests.at(-1)?.body||{};
  check('mcp-private-key-jwt','The agent redeems its code with a JWT assertion and no secret, and the flow completes',carol.page.status===200&&/user_/.test(body(carol.page))&&form.grant_type==='authorization_code'&&form.client_assertion_type===assertionType&&typeof form.client_assertion==='string'&&form.client_secret===undefined&&!tokenRequests.at(-1).headers.authorization,body(carol.page));
  const assertion=parts(form.client_assertion),valid=await verifySignature(await importPublicJWK(key),assertion.chunks,assertion.signature);
  check('mcp-private-key-jwt','The assertion is issued by and about the document URL, for the issuer, with a jti, RS256 by the published key',valid&&assertion.header.alg==='RS256'&&assertion.header.kid===key.kid&&assertion.claims.iss===documentURL&&assertion.claims.sub===documentURL&&assertion.claims.aud==='https://mcp.lab'&&typeof assertion.claims.jti==='string'&&assertion.claims.exp>world.now());
  const attempt=extra=>world.fetch('https://mcp.lab/token',{method:'POST',from:'https://attacker.lab',form:{grant_type:'authorization_code',code:'forged',redirect_uri:'https://keyed.lab/callback',code_verifier:'v'.repeat(43),client_id:documentURL,...extra}});
  const forger=await importKeyPair(unsafeFixtureKeys.google);
  const forged=await signJWT(forger.privateKey,{alg:'RS256',typ:'JWT',kid:key.kid},{iss:documentURL,sub:documentURL,aud:'https://mcp.lab',iat:world.now(),exp:world.now()+300,jti:'forged-1'});
  const refusals=[await attempt({}),await attempt({client_assertion_type:assertionType,client_assertion:form.client_assertion}),await attempt({client_assertion_type:assertionType,client_assertion:forged})];
  check('mcp-private-key-jwt','The provider refuses the agent\'s client without an assertion, with a replayed assertion and with one signed by another key',refusals.every(r=>r.body?.error==='invalid_client'),JSON.stringify(refusals.map(r=>r.body)));
  assert.ok(agent.cfg.privateKeyJwt);
});

// ---- Mutual TLS with client certificates from the lab's root ----
await story('lab-mtls',async world=>{
  await world.provider('https://bank.lab',{profile:'complete'});
  await world.clientCertificate('https://batch.lab',{subject:'CN=batch.lab,O=Ledger'});
  await world.clientCertificate('https://impostor.lab',{subject:'CN=batch.lab,O=Ledger',issuer:'Attacker CA'});
  const registered=await world.fetch('https://bank.lab/register',{method:'POST',from:'https://batch.lab',json:{client_name:'Ledger batch',grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_subject_dn:'CN=batch.lab,O=Ledger',tls_client_certificate_bound_access_tokens:true,scope:'mcp:read'}});
  const form={grant_type:'client_credentials',client_id:registered.body.client_id,scope:'mcp:read'};
  const token=from=>world.fetch('https://bank.lab/token',{method:'POST',from,form,certificate:from!=='https://nobody.lab'});
  const issued=await token('https://batch.lab'),thumbprint=world.clientCertificates.get('https://batch.lab').thumbprint;
  check('lab-mtls','A party with a client certificate from the lab\'s root gets a certificate-bound access token',registered.status===201&&issued.status===200&&decode(issued.body.access_token).claims.cnf?.['x5t#S256']===thumbprint,JSON.stringify([registered.body,issued.body]));
  const refused=[await token('https://nobody.lab'),await token('https://impostor.lab')];
  check('lab-mtls','Without a certificate, or with a certificate of the same subject from an untrusted issuer, it gets none',refused.every(r=>r.body?.error==='invalid_client'),JSON.stringify(refused.map(r=>r.body)));
  const mcp=(from,certificate)=>world.fetch('https://bank.lab/mcp',{method:'POST',from,certificate,headers:{authorization:'Bearer '+issued.body.access_token},json:{jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}}});
  const held=await mcp('https://batch.lab',true),bare=await mcp('https://batch.lab',false),other=await mcp('https://impostor.lab',true);
  check('lab-mtls','The resource takes the bound token only with the same certificate',held.status===200&&bare.status===401&&other.status===401,JSON.stringify([held.status,bare.status,other.status]));
});

// ---- DPoP-bound access tokens through the gateway ----
await story('lab-dpop',async world=>{
  await world.provider('https://bank.lab',{profile:'complete'});
  const key=await importKeyPair(unsafeFixtureKeys.rotation);
  const proof=async(htu,extra={})=>signJWT(key.privateKey,{alg:'RS256',typ:'dpop+jwt',jwk:key.jwk},{htm:'POST',htu,iat:world.now(),jti:'proof-'+Math.random().toString(36).slice(2),...extra});
  const registered=await world.fetch('https://bank.lab/register',{method:'POST',from:'https://agent.lab',json:{client_name:'Ledger agent',grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_post',dpop_bound_access_tokens:true,scope:'mcp:read'}});
  const issued=await world.fetch('https://bank.lab/token',{method:'POST',from:'https://agent.lab',headers:{dpop:await proof('https://bank.lab/token')},form:{grant_type:'client_credentials',client_id:registered.body.client_id,client_secret:registered.body.client_secret,scope:'mcp:read'}});
  const token=issued.body.access_token;
  check('lab-dpop','The DPoP header at the token endpoint gets a DPoP-bound token',issued.status===200&&issued.body.token_type==='DPoP'&&typeof decode(token).claims.cnf?.jkt==='string',JSON.stringify(issued.body));
  const call=async(authorization,dpop)=>world.fetch('https://bank.lab/mcp',{method:'POST',from:'https://agent.lab',headers:{authorization,...(dpop?{dpop}:{})},json:{jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}}});
  const held=await call('DPoP '+token,await proof('https://bank.lab/mcp',{ath:await hash(token)})),asBearer=await call('Bearer '+token);
  const challenge=asBearer.headers['WWW-Authenticate']||'';
  check('lab-dpop','The resource takes it with the DPoP authorization scheme and a proof, and refuses it as a Bearer token with a challenge that offers both schemes and names the resource metadata',held.status===200&&asBearer.status===401&&/^Bearer resource_metadata="https:\/\/bank\.lab\/\.well-known\/oauth-protected-resource\/mcp"/.test(challenge)&&/, DPoP algs="RS256", resource_metadata="https:\/\/bank\.lab\/\.well-known\/oauth-protected-resource\/mcp"/.test(challenge),JSON.stringify([held.status,held.body,challenge]));
});

for(const c of cases)for(const name of c.checks)assert.ok(checks.some(([id,n])=>id===c.id&&n===name),'Undischarged XML check '+c.id+': '+name);
for(const [id,name] of checks)assert.ok(cases.some(c=>c.id===id&&c.checks.includes(name)),'Undeclared assertion '+id+': '+name);
const engine=wasm?'tinyactors-wasm':'tinyactors-embedded',esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/final-transport-lab'+(wasm?'-wasm':'')+'.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+engine+'" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
console.log('final transport in the lab: '+checks.length+' checks passed');
