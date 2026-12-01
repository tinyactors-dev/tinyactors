import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import https,{request} from 'node:https';
import {execFileSync} from 'node:child_process';
import {generateKeyPairSync,sign} from 'node:crypto';
import {mkdtempSync,readFileSync,rmSync,writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {fetchDocument} from './document-fetch.mjs';
import {clientMetadataFetchOptions} from './client-metadata-validation.mjs';
import {Adapters,config,b64,random,hash} from './adapters.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {Scenario} from './exercise.mjs';
import {sxmlPath} from './toolchain.mjs';

const source='scenarios/document-fetch-compliance.xml';
execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',source]);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+source,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[],negotiationResults=[],cacheResults=[];
const directory=mkdtempSync(join(tmpdir(),'corpo-document-fetch-'));
execFileSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-keyout',join(directory,'key.pem'),'-out',join(directory,'cert.pem'),'-days','1','-subj','/CN=peer.example','-addext','subjectAltName=DNS:peer.example'],{stdio:'ignore'});
const ca=readFileSync(join(directory,'cert.pem')),pair=generateKeyPairSync('rsa',{modulusLength:2048}),publicKey={...pair.publicKey.export({format:'jwk'}),kid:'remote-key',use:'sig',alg:'RS256'};
const objects=new Map(),received=[],holdResponses=new Map(),releaseResponses=new Map();let verifiedConnections=0;
const unsigned=claims=>b64(JSON.stringify({alg:'none'}))+'.'+b64(JSON.stringify(claims))+'.';
const server=https.createServer({key:readFileSync(join(directory,'key.pem')),cert:ca},(req,res)=>{
 const observation={path:req.url,method:req.method,accept:req.headers.accept};received.push(observation);res.once('finish',()=>{observation.status=res.statusCode});
 const url=new URL(req.url,'https://peer.example'),json=req.headers.accept==='application/json';
 if(url.pathname.startsWith('/mutable-client/')){const entry=objects.get(req.url);res.setHeader('Content-Type','application/json');if(entry.control!==undefined)res.setHeader('Cache-Control',entry.control);res.writeHead(entry.status||200);return res.end(JSON.stringify(entry.body));}
 if(url.pathname.startsWith('/accept-required/')){
  res.setHeader('Content-Type','application/json');res.setHeader('Cache-Control','no-store');
  if(!json){res.writeHead(406);return res.end(JSON.stringify({error:'json_accept_required'}));}
  return res.end(JSON.stringify({client_id:'https://peer.example'+req.url,client_name:'Negotiated JSON client',redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'}));
 }
 res.setHeader('Content-Type',json?'application/json':'application/oauth-authz-req+jwt');
 if(url.pathname.startsWith('/shape-')){
  res.setHeader('Cache-Control','max-age=60');
  return res.end({'/shape-array':'[]','/shape-null':'null','/shape-string':'"value"','/shape-number':'1','/shape-boolean':'true'}[url.pathname]);
 }
 if(url.pathname==='/cache'){
  res.setHeader('Cache-Control','max-age=60');
  return res.end(json?'{"kind":"json-document"}':unsigned({kind:'request-object'}));
 }
 if(url.pathname==='/versioned')res.setHeader('Cache-Control','max-age=60');
 if(url.pathname==='/versioned-race'){
  res.setHeader('Cache-Control','max-age=60');
  const body=objects.get(req.url),held=holdResponses.get(req.url);
  if(held){holdResponses.delete(req.url);releaseResponses.set(req.url,()=>res.end(body));held();return;}
  return res.end(body);
 }
 if(url.pathname==='/client.v1.json')return res.end(JSON.stringify({client_id:'https://peer.example'+req.url,client_name:'Verified TLS client',redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none'}));
 if(!json)return res.end(objects.get(req.url)||unsigned({kind:'request-object'}));
 res.end(JSON.stringify({keys:[publicKey]}));
});
await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
const resolve=async()=>[{address:'93.184.216.34',family:4}];
const dial=(url,options,callback)=>{
 options.lookup(url.hostname,{},(error,address,family)=>{assert.equal(error,null);assert.equal(address,'93.184.216.34');assert.equal(family,4)});
 options.lookup(url.hostname,{all:true},(error,addresses)=>{assert.equal(error,null);assert.deepEqual(addresses,[{address:'93.184.216.34',family:4}])});
 const outgoing=request({...options,hostname:'127.0.0.1',port:server.address().port,path:url.pathname+url.search,servername:'peer.example',ca,lookup:undefined},callback);
 outgoing.once('socket',socket=>{
  const verified=()=>{assert.equal(socket.authorized,true);verifiedConnections++};
  if(socket.authorized)verified();else socket.once('secureConnect',verified);
 });
 return outgoing;
};
class NetworkAdapters extends Adapters {
 constructor(){super();this.documentsFetched=[];this.documentReplies=[];}
 async perform(type,event,data,session){
  if(type==='urn:corpo:http' && ['http.document','http.request-object'].includes(event)){
   this.effects.push({type,event,session:String(session),data:structuredClone(data)});
   this.documentsFetched.push(data.url);
   const selectedDial=this.clientAcceptOverride===undefined?dial:(url,options,callback)=>dial(url,{...options,headers:{...options.headers,Accept:this.clientAcceptOverride}},callback);
   const reply=await fetchDocument(data.url,{resolve,dial:selectedDial,...(event==='http.request-object'?{representation:'request-object'}:data.clientPolicy?clientMetadataFetchOptions(data.url,data.clientPolicy):{})});
   this.documentReplies.push(reply);
   return [event==='http.document'?'http.documented':'http.request-object.ok',reply];
  }
  return super.perform(type,event,data,session);
 }
}
try{
 for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
  const adapters=new NetworkAdapters(),host=new Type(adapters),driver=new Scenario(host,adapters),checks=[];
  driver.cfg=config(undefined,undefined,'oidc-dynamic');
  const check=(name,value)=>{assert.ok(value,name);checks.push(name)};
  const base={redirect_uris:['https://rp.example/callback'],token_endpoint_auth_method:'none',grant_types:['implicit'],response_types:['id_token']};
  const auth=(client_id,extra={})=>({client_id,redirect_uri:base.redirect_uris[0],response_type:'id_token',scope:'openid',nonce:random(),browserBinding:random(),flow:random(),...extra});
  async function register(extra){const response=(await driver.start('register',{...base,...extra})).response;assert.equal(response.status,201,JSON.stringify(response));return response.body;}
  async function completeObjectAuthorization(started,authorization,nonce,state){
   const upstream=authorizationURL(started.response);
   assert.equal(started.response.status,302,JSON.stringify(started.response));assert.equal(upstream.origin,'https://accounts.google.com');
   const code=adapters.issueGoogleCode(upstream.searchParams.get('nonce'),{},upstream.searchParams.get('code_challenge'),{authorization:upstream});
   const consent=await driver.input(started.actor,'google.callback',{state:upstream.searchParams.get('state'),code,browserBinding:authorization.browserBinding});
   assert.equal(consent.body.view,'consent',JSON.stringify(consent));
   const response=await driver.input(started.actor,'consent.submit',{csrf:consent.body.csrf,approve:true,browserBinding:authorization.browserBinding});
   assert.equal(response.status,302,JSON.stringify(response));
   const fields=new URLSearchParams(authorizationURL(response).hash.slice(1)),identity=await adapters.verifyJWT('corpo',fields.get('id_token'));
   assert.equal(identity.valid,true);assert.equal(identity.claims.nonce,nonce);assert.equal(fields.get('state'),state);
  }
  try{
   for(const uri of ['https://peer.example/','https://peer.example/keys?tenant=one','https://peer.example/keys?tenant=two#keyset-one']){
    const client=await register({jwks_uri:uri,request_object_signing_alg:'RS256'});
    const input=b64(JSON.stringify({alg:'RS256',kid:publicKey.kid}))+'.'+b64(JSON.stringify({client_id:client.client_id,response_type:'id_token',scope:'openid',nonce:'signed-object-nonce',state:'signed-object-state'}));
    const jwt=input+'.'+sign('RSA-SHA256',Buffer.from(input),pair.privateKey).toString('base64url');
    const authorization=auth(client.client_id,{request:jwt}),started=await driver.start('authorize',authorization);
    await completeObjectAuthorization(started,authorization,'signed-object-nonce','signed-object-state');
    assert.ok(adapters.documentsFetched.includes(uri));
   }
   check('Signed Request Objects retrieve registered root and query JWKS URLs over verified TLS',true);
   check('Registered JWKS URI fragments remain fetchable without appearing on the wire',received.some(r=>r.path==='/keys?tenant=two'&&r.method==='GET')&&!received.some(r=>r.path.includes('#')));
   for(const uri of ['https://peer.example/','https://peer.example/?tenant=one#version-one']){
    const client=await register({request_uris:[uri],request_object_signing_alg:'none'}),url=new URL(uri);
    objects.set(url.pathname+url.search,unsigned({client_id:client.client_id,response_type:'id_token',scope:'openid',nonce:'uri-object-nonce',state:'uri-object-state'}));
    const authorization=auth(client.client_id,{request_uri:uri}),started=await driver.start('authorize',authorization);
    await completeObjectAuthorization(started,authorization,'uri-object-nonce','uri-object-state');
    assert.ok(received.some(r=>r.path===url.pathname+url.search&&r.method==='GET'));assert.ok(!received.some(r=>r.path.includes('#')));
   }
   check('Registered root and query Request Object URLs are fetched without sending fragments',true);

   const versionedPath='/versioned?engine='+engine,versionedBase='https://peer.example'+versionedPath;
   const objectFor=value=>unsigned({response_type:'id_token',scope:'openid',nonce:'nonce-'+value,state:'state-'+value});
   const contents={A:objectFor('A'),B:objectFor('B')};
   const versions=[versionedBase+'#'+hash(contents.A),versionedBase+'#'+hash(contents.B)];
   const versionedClient=await register({request_uris:versions,request_object_signing_alg:'none'});
   const versionedBefore=received.filter(r=>r.path===versionedPath).length;
   objects.set(versionedPath,contents.A);
   const firstVersion=auth(versionedClient.client_id,{request_uri:versions[0],prompt:'consent'});
   await completeObjectAuthorization(await driver.start('authorize',firstVersion),firstVersion,'nonce-A','state-A');
   objects.set(versionedPath,contents.B);
   for(const uri of [versions[1],versions[0]]){
    const authorization=auth(versionedClient.client_id,{request_uri:uri,prompt:'consent'});
    await completeObjectAuthorization(await driver.start('authorize',authorization),authorization,'nonce-B','state-B');
   }
   check('A changed Request Object fragment invalidates every cached older fragment version',received.filter(r=>r.path===versionedPath).length===versionedBefore+3);
   const repeatedVersion=auth(versionedClient.client_id,{request_uri:versions[0],prompt:'consent'});
   await completeObjectAuthorization(await driver.start('authorize',repeatedVersion),repeatedVersion,'nonce-B','state-B');
   check('The unchanged current Request Object fragment still uses its valid cache entry',received.filter(r=>r.path===versionedPath).length===versionedBefore+3);

   const racePath='/versioned-race?engine='+engine,raceBase='https://peer.example'+racePath;
   const firstArrival=new Promise(resolve=>holdResponses.set(racePath,resolve));
   objects.set(racePath,contents.A);
   const delayed=fetchDocument(raceBase+'#'+hash(contents.A),{resolve,dial,representation:'request-object'});
   await firstArrival;
   objects.set(racePath,contents.B);
   assert.equal((await fetchDocument(raceBase+'#'+hash(contents.B),{resolve,dial,representation:'request-object'})).body,contents.B);
   releaseResponses.get(racePath)();releaseResponses.delete(racePath);
   assert.equal((await delayed).body,contents.A,'An earlier caller receives its own completed response');
   const raceBefore=received.filter(r=>r.path===racePath).length;
   assert.equal((await fetchDocument(raceBase+'#'+hash(contents.A),{resolve,dial,representation:'request-object'})).body,contents.B);
   check('Late Request Object responses cannot restore an invalidated fragment cache entry',received.filter(r=>r.path===racePath).length===raceBefore+1);

   const cimdReq=uri=>({client_id:uri,redirect_uri:base.redirect_uris[0],response_type:'code',scope:'openid',code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',browserBinding:random(),flow:random()});
   const validCimd=(await driver.start('authorize',cimdReq('https://peer.example/client.v1.json'))).response;
   check('CIMD identifiers with valid dotted filenames still fetch and authorize',isAuthorizationNavigation(validCimd)&&authorizationURL(validCimd).origin==='https://accounts.google.com');
   for(const path of ['/./client.json','/../client.json','/a/./client.json','/a/../client.json','/%2e/client.json','/%2E%2e/client.json','/.%2e/client.json','/%2e./client.json','/a/%2E/client.json','/a/%2e%2e/client.json']){
    const before=adapters.documentsFetched.length,response=(await driver.start('authorize',cimdReq('https://peer.example'+path))).response;
    assert.equal(response.status,400,path);assert.equal(adapters.documentsFetched.length,before,path);
   }
   check('CIMD dot and percent-encoded dot segments are rejected before document fetching',true);
   for(const uri of ['https://peer.example/','https://peer.example/client.json?tenant=one','https://peer.example/client.json#fragment','http://peer.example/client.json','https://user:password@peer.example/client.json']){
    const before=adapters.documentsFetched.length,response=(await driver.start('authorize',cimdReq(uri))).response;
    assert.equal(response.status,400,uri);assert.equal(adapters.documentsFetched.length,before,uri);
   }
   check('Generic URL support preserves the stricter CIMD identifier boundary',true);
   const savedConfig=driver.cfg;
   try{
    for(const profile of ['oauth21','oidc-dynamic']){
     driver.cfg=config(undefined,undefined,profile);
     const uri='https://peer.example/accept-required/'+engine+'/'+profile+'.json',path=new URL(uri).pathname;
     const input={...cimdReq(uri),scope:'mcp:read',prompt:'none'};
     const badStart=received.length;adapters.clientAcceptOverride='text/plain';let bad;
     try{bad=(await driver.start('authorize',input)).response;}finally{adapters.clientAcceptOverride=undefined;}
     const badWire=received.slice(badStart).filter(request=>request.path===path);
     check('A non-JSON Accept receives 406 and cannot supply client metadata',bad.status===400&&bad.body.error==='invalid_client'&&bad.headers.Location===undefined&&badWire.length===1&&badWire[0].accept==='text/plain'&&badWire[0].status===406&&adapters.documentReplies.at(-1).status===400);
     const goodStart=received.length,good=(await driver.start('authorize',{...input,flow:random()})).response;
     const goodWire=received.slice(goodStart).filter(request=>request.path===path);
     check('Canonical CIMD discovery negotiates application/json over verified TLS',isAuthorizationNavigation(good)&&authorizationURL(good).origin==='https://rp.example'&&authorizationURL(good).searchParams.get('error')==='login_required'&&goodWire.length===1&&goodWire[0].method==='GET'&&goodWire[0].accept==='application/json'&&goodWire[0].status===200&&adapters.documentReplies.at(-1).status===200);
     negotiationResults.push({engine,profile});
    }
   }finally{driver.cfg=savedConfig;adapters.clientAcceptOverride=undefined;}

   const cacheConfig=driver.cfg;
   try{for(const profile of ['oauth21','oidc-dynamic']){
    driver.cfg=config(undefined,undefined,profile);
    const identifier='https://peer.example/mutable-client/'+engine+'/'+profile+'.json',path=new URL(identifier).pathname,body={client_id:identifier,client_name:'Cache policy client',redirect_uris:base.redirect_uris,token_endpoint_auth_method:'none'};
    const input={...cimdReq(identifier),scope:'mcp:read',prompt:'none'},policy={profile,scopes:driver.cfg.scopes,mcpRedirectPolicy:false},options={resolve,dial,...clientMetadataFetchOptions(identifier,policy)};
    const before=received.filter(r=>r.path===path).length;
    objects.set(path,{control:'max-age=999999',body:{...body,redirect_uris:[]}});assert.equal((await driver.start('authorize',input)).response.status,400);
    objects.set(path,{control:'max-age=999999',body});assert.equal((await driver.start('authorize',{...input,flow:random()})).response.status,302);assert.equal(received.filter(r=>r.path===path).length,before+2);
    check('CIMD semantic validation happens before cache admission',true);
    objects.set(path,{status:503,body:{error:'unavailable'}});assert.equal((await fetchDocument(identifier,{...options,forceRefresh:true})).status,400);
    const afterFailure=received.filter(r=>r.path===path).length;assert.equal((await driver.start('authorize',{...input,flow:random()})).response.status,302);assert.equal(received.filter(r=>r.path===path).length,afterFailure);
    const realNow=Date.now,wall=realNow();Date.now=()=>wall+3601000;try{assert.equal((await fetchDocument(identifier,options)).status,400);}finally{Date.now=realNow;}
    check('A transient CIMD re-fetch preserves prior cache without serving it past the one-hour cap',true);
    const defaultId='https://peer.example/mutable-client/default/'+engine+'/'+profile+'.json',defaultPath=new URL(defaultId).pathname,defaultBody={...body,client_id:defaultId},defaultOptions={resolve,dial,...clientMetadataFetchOptions(defaultId,policy)};
    objects.set(defaultPath,{body:defaultBody});const defaultBefore=received.filter(r=>r.path===defaultPath).length;await fetchDocument(defaultId,defaultOptions);await fetchDocument(defaultId,defaultOptions);assert.equal(received.filter(r=>r.path===defaultPath).length,defaultBefore+1);
    const actualNow=Date.now,tick=actualNow();Date.now=()=>tick+61000;try{await fetchDocument(defaultId,defaultOptions);}finally{Date.now=actualNow;}assert.equal(received.filter(r=>r.path===defaultPath).length,defaultBefore+2);
    check('CIMD without cache directives uses a bounded one-minute default',true);
    const privateId='https://peer.example/mutable-client/private/'+engine+'/'+profile+'.json',privatePath=new URL(privateId).pathname;objects.set(privatePath,{control:'private, max-age=60',body:{...body,client_id:privateId}});const privateBefore=received.filter(r=>r.path===privatePath).length;for(let n=0;n<2;n++)await fetchDocument(privateId,{resolve,dial,...clientMetadataFetchOptions(privateId,policy)});assert.equal(received.filter(r=>r.path===privatePath).length,privateBefore+2);
    check('Private metadata responses are not admitted to the shared cache',true);
    const largeId='https://peer.example/mutable-client/oversize/'+engine+'/'+profile+'.json',largePath=new URL(largeId).pathname;objects.set(largePath,{body:{...body,client_id:largeId,padding:'x'.repeat(6000)}});assert.equal((await fetchDocument(largeId,{resolve,dial,...clientMetadataFetchOptions(largeId,policy)})).status,400);
    check('Client metadata responses are limited to five KiB',true);cacheResults.push({engine,profile});
   }}finally{driver.cfg=cacheConfig;}

   for(const shape of ['array','null','string','number','boolean']){
    const response=(await driver.start('authorize',cimdReq('https://peer.example/shape-'+shape))).response;
    assert.equal(response.status,400,shape);
    assert.deepEqual(adapters.documentReplies.at(-1),{status:400,body:{}});
   }
   check('Non-object JSON becomes a contract-valid failed document reply',true);
   const malformed='https://peer.example/shape-array?engine='+engine,beforeMalformed=received.length;
   assert.equal((await fetchDocument(malformed,{resolve,dial})).status,400);
   assert.equal((await fetchDocument(malformed,{resolve,dial})).status,400);
   check('Rejected JSON shapes are not cached as successful documents',received.length===beforeMalformed+2);

   const cacheUri='https://peer.example/cache?engine='+engine,beforeCache=received.length;
   assert.equal((await fetchDocument(cacheUri,{resolve,dial})).body.kind,'json-document');
   assert.equal((await fetchDocument(cacheUri,{resolve,dial})).body.kind,'json-document');
   const text=await fetchDocument(cacheUri,{resolve,dial,representation:'request-object'});assert.equal(typeof text.body,'string');
   assert.equal((await fetchDocument(cacheUri,{resolve,dial,representation:'request-object'})).body,text.body);
   check('JSON and Request Object cache entries remain isolated by representation',received.length===beforeCache+2);
   await fetchDocument(cacheUri,{resolve,dial,forceRefresh:true});
   check('Forced JSON refresh performs another verified TLS fetch',received.length===beforeCache+3);

   let dnsCalls=0;const sentinel=async()=>{dnsCalls++;throw Error('unexpected DNS resolution')};
   for(const uri of ['http://peer.example/','https://user:password@peer.example/'])assert.deepEqual(await fetchDocument(uri,{resolve:sentinel,dial}),{status:400,body:{}});
   assert.deepEqual(await fetchDocument('https://peer.example/',{resolve:sentinel,dial,representation:'unsupported'}),{status:400,body:{}});
   check('Insecure URLs credentials and unsupported representations fail before DNS',dnsCalls===0);
   const beforePrivate=received.length;
   assert.deepEqual(await fetchDocument('https://peer.example/private?engine='+engine,{resolve:async()=>[{address:'127.0.0.1',family:4}],dial}),{status:400,body:{}});
   check('Newly accepted URL forms still reject private resolved destinations',received.length===beforePrivate);

   for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing document-fetch assertion '+name);
   for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared document-fetch assertion '+name);
   results.push({engine,checks});console.log(engine+': '+checks.length+' document fetch and identifier compliance checks passed');
  }finally{await host.close();adapters.close()}
 }
 assert.ok(verifiedConnections>0,'No verified TLS connection was exercised');
 assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint,'Source changed during document-fetch tests');
 const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
 const render=(row,c,profile)=>'<t:result scenario="'+c.id+'" engine="'+row.engine+'" profile="'+profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>';
 const negotiationCase=cases.find(c=>c.id==='cimd-json-accept-negotiation');assert.ok(negotiationCase);
 const cacheCase=cases.find(c=>c.id==='cimd-cache-validation');assert.ok(cacheCase);
 writeFileSync('evidence/document-fetch-compliance.xml','<t:results xmlns:t="urn:corpo:tests" profile="shared" fingerprint="'+fingerprint+'">'+results.flatMap(row=>cases.filter(c=>c!==negotiationCase&&c!==cacheCase).map(c=>render(row,c,'oidc-dynamic'))).join('')+negotiationResults.map(row=>render(row,negotiationCase,row.profile)).join('')+cacheResults.map(row=>render(row,cacheCase,row.profile)).join('')+'</t:results>');
}finally{server.closeAllConnections();await new Promise(resolve=>server.close(resolve));rmSync(directory,{recursive:true,force:true})}
