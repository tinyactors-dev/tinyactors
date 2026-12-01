// Mutual-TLS client authentication and certificate-bound access tokens (RFC 8705;
// OAuth 2.1 1.5 and 1.6, "additional transport-layer security mechanisms") over
// real Node HTTPS, with openssl-made certificates: the server terminates TLS and
// asks for a client certificate (server.mjs, tls), the gateway hands the
// certificate to the charts (mtls.mjs), client-auth.scxml authenticates
// tls_client_auth clients with it, token.scxml binds the access token to its
// thumbprint and access-check.scxml accepts the token only over the same
// certificate. A strict profile offers none of it.
import assert from 'node:assert/strict';
import https,{request} from 'node:https';
import {X509Certificate,createHash} from 'node:crypto';
import {execFileSync as run} from 'node:child_process';
import {mkdtempSync,readFileSync,rmSync,writeFileSync as writeFile} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {execFileSync,writeFileSync,fastContext} from './testing/test-tools.mjs';
import {createGateway} from './gateway.mjs';
import {EmbeddedHost} from './hosts.mjs';
import {DeterministicAdapters} from './testing/deterministic-adapters.mjs';
import {config} from './testing/scenario-config.mjs';
import {tlsClientCertificate} from './mtls.mjs';
import {sxmlPath} from './toolchain.mjs';

// Real TLS needs openssl and sockets: the in-process TinyActors fast suite leaves this
// test to its own stage (work/final-transport-stages.json).
if(fastContext){console.log('Mutual TLS over HTTPS: run as its own stage');}else{
const xmlFile='scenarios/final-transport-tls.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),checks=[];
const check=(name,condition,detail='')=>{assert.ok(condition,name+' '+detail);if(!checks.includes(name))checks.push(name)};

// ---- Certificates (openssl): the server's, a client CA, and three client certificates ----
const dir=mkdtempSync(join(tmpdir(),'corpo-mtls-')),file=name=>join(dir,name);
const openssl=args=>run('openssl',args,{stdio:'ignore'});
openssl(['req','-x509','-newkey','rsa:2048','-nodes','-keyout',file('server-key.pem'),'-out',file('server.pem'),'-days','1','-subj','/CN=corpo.test','-addext','subjectAltName=DNS:corpo.test']);
openssl(['req','-x509','-newkey','rsa:2048','-nodes','-keyout',file('ca-key.pem'),'-out',file('ca.pem'),'-days','1','-subj','/CN=Corpo Test Client CA','-addext','basicConstraints=critical,CA:TRUE','-addext','keyUsage=critical,keyCertSign']);
const clientCertificate=(name,subject,dns,{selfSigned=false}={})=>{
  writeFile(file(name+'.ext'),'subjectAltName=DNS:'+dns+'\nextendedKeyUsage=clientAuth\n');
  if(selfSigned)openssl(['req','-x509','-newkey','rsa:2048','-nodes','-keyout',file(name+'-key.pem'),'-out',file(name+'.pem'),'-days','1','-subj',subject,'-addext','subjectAltName=DNS:'+dns]);
  else{openssl(['req','-new','-newkey','rsa:2048','-nodes','-keyout',file(name+'-key.pem'),'-out',file(name+'.csr'),'-subj',subject]);openssl(['x509','-req','-in',file(name+'.csr'),'-CA',file('ca.pem'),'-CAkey',file('ca-key.pem'),'-CAcreateserial','-out',file(name+'.pem'),'-days','1','-extfile',file(name+'.ext')])}
  return{key:readFileSync(file(name+'-key.pem')),cert:readFileSync(file(name+'.pem'))};
};
const batch=clientCertificate('batch','/O=Ledger/CN=batch.ledger.example','batch.ledger.example');
const other=clientCertificate('other','/O=Ledger/CN=reports.ledger.example','reports.ledger.example');
const rogue=clientCertificate('rogue','/O=Ledger/CN=batch.ledger.example','batch.ledger.example',{selfSigned:true});
const serverCert=readFileSync(file('server.pem'));
// x5t#S256 (RFC 8705 3.1): base64url(SHA-256(DER)).
const thumbprint=pem=>createHash('sha256').update(new X509Certificate(pem).raw).digest('base64url');
const decode=jwt=>JSON.parse(Buffer.from(jwt.split('.')[1],'base64url'));

const apps=[];
async function provider(profile){
  // The provider as server.mjs composes it, on the deterministic processors, behind
  // Node's HTTPS server that asks for client certificates and trusts the client CA.
  let counter=0;const random=()=>profile+'-'+(++counter)+'-'+'x'.repeat(32);
  const gateway=createGateway({origin:()=>'https://corpo.test',cfg:()=>config('https://corpo.test',undefined,profile),random,digest:text=>createHash('sha256').update(text).digest('hex'),
    privateAddress:()=>false,allowedHosts:()=>[],inspectorKeyMatches:null,fixtureGoogle:false,registrationRequestsPerMinute:1000,registrationConcurrentLimit:100,actorRuntime:'tinyactors',authorizationProfile:profile,log:message=>console.error(message),clientCertificate:tlsClientCertificate});
  const adapters=new DeterministicAdapters({seed:'final-transport-tls-'+profile,...gateway.hooks}),host=new EmbeddedHost(adapters,{realClock:true});gateway.attach({host,adapters});
  const server=https.createServer({key:readFileSync(file('server-key.pem')),cert:serverCert,ca:readFileSync(file('ca.pem')),requestCert:true,rejectUnauthorized:false,minVersion:'TLSv1.2'},gateway.handle);
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  const app={server,close:async()=>{await gateway.close();server.closeAllConnections();await new Promise(resolve=>server.close(resolve));await host.close();adapters.close()}};apps.push(app);
  // An HTTPS client on its own connection (no agent: a certificate per request),
  // presenting identity, verifying the server's certificate for corpo.test.
  const call=(method,path,{identity=null,json=null,form=null,headers={}}={})=>new Promise((resolve,reject)=>{
    const body=json?JSON.stringify(json):form?new URLSearchParams(form).toString():'';
    const r=request({host:'127.0.0.1',port:app.server.address().port,servername:'corpo.test',ca:serverCert,agent:false,method,path,...(identity||{}),
      headers:{host:'corpo.test',...(json?{'content-type':'application/json'}:form?{'content-type':'application/x-www-form-urlencoded'}:{}),'content-length':Buffer.byteLength(body),...headers}},res=>{
      const chunks=[];res.on('data',c=>chunks.push(c));res.on('end',()=>{const text=Buffer.concat(chunks).toString();let parsed=text;try{parsed=JSON.parse(text)}catch{}resolve({status:res.statusCode,headers:res.headers,body:parsed})});
    });r.on('error',reject);r.end(body);
  });
  return{app,call};
}
try{
  const {call}=await provider('complete');
  const metadata=(await call('GET','/.well-known/oauth-authorization-server')).body;
  check('The complete profile advertises tls_client_auth at every authenticated endpoint and certificate-bound access tokens',['token','revocation','introspection'].every(e=>metadata[e+'_endpoint_auth_methods_supported'].includes('tls_client_auth'))&&metadata.tls_client_certificate_bound_access_tokens===true&&(await call('GET','/.well-known/oauth-protected-resource/mcp')).body.tls_client_certificate_bound_access_tokens===true,JSON.stringify(metadata));
  const registered=await call('POST','/register',{json:{client_name:'Ledger batch',grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_subject_dn:'CN=batch.ledger.example,O=Ledger',tls_client_certificate_bound_access_tokens:true,scope:'mcp:read'}});
  const ambiguous=await call('POST','/register',{json:{grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_subject_dn:'CN=batch.ledger.example,O=Ledger',tls_client_auth_san_dns:'batch.ledger.example',scope:'mcp:read'}});
  check('A client registers for tls_client_auth with its certificate\'s subject DN and gets no client secret',registered.status===201&&registered.body.token_endpoint_auth_method==='tls_client_auth'&&registered.body.client_secret===undefined&&ambiguous.status===400&&ambiguous.body.error==='invalid_client_metadata',JSON.stringify([registered.body,ambiguous.body]));
  const clientId=registered.body.client_id,form={grant_type:'client_credentials',client_id:clientId,scope:'mcp:read'};
  const issued=await call('POST','/token',{form,identity:batch});
  check('Over a TLS connection that presents its CA-signed certificate the client gets an access token bound to the certificate\'s SHA-256 thumbprint',issued.status===200&&issued.body.token_type==='Bearer'&&decode(issued.body.access_token).cnf?.['x5t#S256']===thumbprint(batch.cert),JSON.stringify(issued.body));
  const refused=[await call('POST','/token',{form}),await call('POST','/token',{form,identity:rogue}),await call('POST','/token',{form,identity:other})];
  check('Without a certificate, with a self-signed certificate of the same subject, or with another client\'s CA-signed certificate, the token request is invalid_client',refused.every(r=>[400,401].includes(r.status)&&r.body.error==='invalid_client'),JSON.stringify(refused.map(r=>[r.status,r.body])));
  const mcp=identity=>call('POST','/mcp',{identity,json:{jsonrpc:'2.0',id:1,method:'tools/call',params:{name:'whoami'}},headers:{authorization:'Bearer '+issued.body.access_token,accept:'application/json, text/event-stream'}});
  const holder=await mcp(batch),again=await mcp(batch),bare=await mcp(null),stranger=await mcp(other);
  check('The resource accepts the bound token only over a connection that presents the same certificate',holder.status===200&&holder.body.result?.content?.[0]?.text===clientId&&again.status===200&&bare.status===401&&stranger.status===401&&/error="invalid_token"/.test(stranger.headers['www-authenticate']),JSON.stringify([holder,bare,stranger].map(r=>[r.status,r.body])));
  const strict=await provider('oauth21');
  const strictMetadata=(await strict.call('GET','/.well-known/oauth-authorization-server')).body;
  const strictRegistration=await strict.call('POST','/register',{json:{grant_types:['client_credentials'],token_endpoint_auth_method:'tls_client_auth',tls_client_auth_subject_dn:'CN=batch.ledger.example,O=Ledger'}});
  check('A strict profile neither advertises nor registers tls_client_auth',!strictMetadata.token_endpoint_auth_methods_supported.includes('tls_client_auth')&&strictMetadata.tls_client_certificate_bound_access_tokens===undefined&&strictRegistration.status===400&&strictRegistration.body.error==='invalid_client_metadata',JSON.stringify(strictRegistration.body));
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
  console.log('Mutual TLS over HTTPS: '+checks.length+' checks passed');
}finally{for(const app of apps)await app.close();rmSync(dir,{recursive:true,force:true})}
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/final-transport-tls.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="tinyactors-embedded" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
}
