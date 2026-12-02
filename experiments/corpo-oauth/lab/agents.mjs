// More parties of the lab's world: MCP agents (charts/mcp-client.scxml), the
// metadata documents clients publish (charts/client-metadata-document.scxml),
// and a protected resource that is not a provider (an MCP server that trusts an
// authorization server of the world). Each agent is a tinyactors host of its
// own, as a client application is in world.client.
import {LabProcessors} from './processors.mjs';
import {ActorHost} from './actor-host.mjs';
import {importPublicJWK,parts,verifySignature} from './crypto.mjs';

/** A host for a client party: its processors, its actors, the answers they send. */
export async function clientHost(world,origin,{platform=null}={}) {
  const pending=new Map();let counter=0;
  const processors=await LabProcessors.create({world,name:origin,platform,hooks:{onResponse:response=>{const done=pending.get(response.requestId);if(done){pending.delete(response.requestId);done(response)}}}});
  const host=new ActorHost({tinyactors:world.tinyactors,image:world.image,processors,system:new URL(origin).hostname.replaceAll('.','-'),datamodel:world.datamodel,observe:event=>world.trace({...event,party:origin})});
  // Sends an event that is answered with an http.response: start() returns once
  // the actors are idle, with the answer to come; answer() waits for it.
  const start=async(actor,event,data,{timeoutMs=30000}={})=>{
    const requestId=origin+'#'+(++counter),reply=new Promise(resolve=>pending.set(requestId,resolve));
    await host.send(actor,event,{...data,requestId});await host.settle({timeoutMs});
    let timer;const answered=Promise.race([reply,new Promise(resolve=>{timer=setTimeout(()=>resolve({status:504,headers:{},body:{error:'no_answer'}}),timeoutMs)})]).finally(()=>clearTimeout(timer));
    return {answered};
  };
  const answer=async(actor,event,data,options)=>(await start(actor,event,data,options)).answered;
  world.clientHosts??=[];world.clientHosts.push(host);
  return {host,processors,answer,start};
}
const page=(response,cookie)=>({status:response.status,headers:{...response.headers,...(cookie?{'Set-Cookie':cookie}:{}),...(typeof response.body==='object'?{'Content-Type':'application/json'}:{})},body:typeof response.body==='object'?JSON.stringify(response.body):response.body});

/** The Client ID Metadata Document a client publishes at url, served by a
    client-metadata-document actor on the client's host. */
export async function publishClientMetadata({host,answer},url,document) {
  const actor=await host.spawn('client-metadata-document',{cfg:{url,document}});await host.idle();
  return {actor,host,serve:request=>answer(actor,'document',{query:request.url.search,cookie:request.headers.cookie||'',userAgent:request.headers['user-agent']||''}).then(r=>page(r))};
}

/** An MCP agent at origin. kind 'web': a site the person's browser uses (/start,
    /callback, /client-info). kind 'native': an app installed on device, driven
    by agent.call(resource, tool), whose redirects the device hands back. */
export async function mcpAgent(world,origin,{kind='web',device=null,appId=null,name=origin,clients=null,cimd=false,cimdDocument=null,software=null,offlineAccess=true,metadataSigners=null,transport='http',command=null,environment=null,schemes=[],claimedHttps=null,privateKeyJwt=false}={}) {
  const app={id:appId||new URL(origin).hostname,deliver:async url=>{if(agent.current===null)return{status:400,headers:{},body:'No request in progress'};await host.send(agent.current,'redirect',{url});await host.settle({timeoutMs:30000});return{status:200,headers:{'Content-Type':'text/plain'},body:'You can close this window and return to '+name}}};
  const base=await clientHost(world,origin,{platform:device?device.platform(app):null}),{host,answer,start}=base;
  const metadataUrl=origin+'/oauth/client.json';
  const nativeDomain=new URL(origin).hostname;
  const redirectUris=kind==='web'?[origin+'/callback']:claimedHttps?[claimedHttps]:schemes.length?[schemes[0]+':/oauth/callback']:['http://127.0.0.1/oauth/callback','http://[::1]/oauth/callback'];
  // privateKeyJwt (with cimd): the agent's own RSA key, made for it alone; its
  // public half goes in the document's jwks (CIMD 6.2), and the agent signs its
  // private_key_jwt assertions with the private half (charts/mcp-client.scxml).
  let keys=null;
  if(privateKeyJwt){
    const pair=await globalThis.crypto.subtle.generateKey({name:'RSASSA-PKCS1-v1_5',modulusLength:2048,publicExponent:new Uint8Array([1,0,1]),hash:'SHA-256'},true,['sign','verify']);
    const exported=await globalThis.crypto.subtle.exportKey('jwk',pair.publicKey),kid=new URL(origin).hostname+'-key-1';
    base.processors.clientKey={privateKey:pair.privateKey,kid};keys={keys:[{kty:'RSA',n:exported.n,e:exported.e,kid,alg:'RS256',use:'sig'}]};
  }
  const document=cimdDocument||{...(keys?{jwks:keys,token_endpoint_auth_method:'private_key_jwt',token_endpoint_auth_methods_supported:['private_key_jwt']}:{}),client_id:metadataUrl,client_name:name,client_uri:origin,redirect_uris:redirectUris,grant_types:['authorization_code','refresh_token'],response_types:['code'],...(keys?{}:{token_endpoint_auth_method:'none'}),application_type:kind==='native'?'native':'web'};
  // The document is served by the client's web server, a host of its own, so a
  // fetch of it never waits behind the agent's own requests.
  const publisher=cimd?await publishClientMetadata(await clientHost(world,origin),metadataUrl,document):null;
  const cfg={kind,transport,name,origin,redirectUri:origin+'/callback',native:{domain:nativeDomain,claimedHttps},clientMetadataUrl:cimd?metadataUrl:null,clients,software,offlineAccess,command,environment,metadataSigners,privateKeyJwt:!!keys};
  const sessions=new Map();
  const agent={kind:'agent',origin,cfg,host,processors:base.processors,app,publisher,document,current:null,sessions,
    /** A native agent's call: spawns a session (or reuses one) and resolves with its answer. */
    async call(resource,tool,{session=null,timeoutMs=30000}={}){const actor=session??await host.spawn('mcp-client',{cfg});agent.current=actor;const {answered}=await start(actor,'call',{resource,tool},{timeoutMs});await device?.settled();return{session:actor,result:answered}},
  };
  world.site(origin,async request=>{
    const path=request.url.pathname;
    if(path==='/oauth/client.json'&&publisher)return publisher.serve(request);
    if(path==='/.well-known/app-links.json')return{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({apps:[app.id]})};
    if(kind!=='web')return{status:404,headers:{},body:'Not found'};
    const session=/(?:^|; )agent=([^;]+)/.exec(request.headers.cookie||'')?.[1];let actor=sessions.get(session);
    if(path==='/start'){
      let cookie=null;
      if(actor===undefined){const id=base.processors.random();actor=await host.spawn('mcp-client',{cfg});sessions.set(id,actor);cookie='agent='+id+'; HttpOnly; Secure; SameSite=Lax; Path=/'}
      return page(await answer(actor,'call',{resource:request.url.searchParams.get('resource'),tool:request.url.searchParams.get('tool')||'whoami'}),cookie);
    }
    if(actor===undefined)return{status:401,headers:{'Content-Type':'text/plain'},body:'No agent session'};
    if(path==='/callback')return page(await answer(actor,'callback',{url:request.url.href}));
    if(path==='/client-info'&&request.method==='POST'){const fields=new URLSearchParams(request.body);return page(await answer(actor,'client-info',{client_id:fields.get('client_id')||'',client_secret:fields.get('client_secret')||''}))}
    return{status:404,headers:{},body:'Not found'};
  });
  if(device)await device.install(app,{schemes,links:claimedHttps?[claimedHttps]:[]});
  return agent;
}

/** An MCP server at origin+'/mcp' that trusts issuer's JWT access tokens
    (RFC 9068) for its resource: its protected resource metadata (RFC 9728), a
    401 challenge naming it, 403 insufficient_scope for a tool that needs more,
    and the bearer methods it accepts (RFC 6750 2: header, form-encoded content,
    query). Every use of a token is recorded in server.uses. */
export function resourceServer(world,origin,{issuer,tools={whoami:'mcp:read'},methods=['header'],challengeScope='mcp:read',metadata={},resourceMetadata=origin+'/.well-known/oauth-protected-resource/mcp'}={}) {
  const resource=origin+'/mcp',server={origin,resource,issuer,uses:[],signedMetadata:null,jwks:null,metadata:{resource,authorization_servers:[issuer],scopes_supported:[...new Set(Object.values(tools).flatMap(s=>s.split(' ')))],bearer_methods_supported:methods,...metadata}};
  const challenge=extra=>'Bearer resource_metadata="'+resourceMetadata+'"'+(challengeScope?', scope="'+challengeScope+'"':'')+(extra||'');
  let keys=null;
  world.site(origin,async request=>{
    const path=request.url.pathname;
    if(path==='/.well-known/oauth-protected-resource/mcp')return{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({...server.metadata,...(server.signedMetadata?{signed_metadata:server.signedMetadata}:{})})};
    if(path==='/jwks'&&server.jwks)return{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify(server.jwks)};
    if(path!=='/mcp')return{status:404,headers:{},body:'Not found'};
    const header=/^Bearer (.+)$/.exec(request.headers.authorization||'')?.[1];
    const form=/x-www-form-urlencoded/.test(request.headers['content-type']||'')?new URLSearchParams(request.body):null;
    const body=form?.get('access_token')??undefined,query=request.url.searchParams.get('access_token')??undefined;
    const found=[['header',header],['body',body],['query',query]].filter(([,v])=>v!==undefined);
    if(found.length>1)return{status:400,headers:{'WWW-Authenticate':'Bearer error="invalid_request"'},body:''};
    if(!found.length)return{status:401,headers:{'WWW-Authenticate':challenge()},body:''};
    const [method,token]=found[0];
    if(!methods.includes(method))return{status:400,headers:{'WWW-Authenticate':'Bearer error="invalid_request", error_description="unsupported method"'},body:''};
    let claims=null;
    try{
      const jwt=parts(token);
      if(!keys||!keys.has(jwt.header.kid)||keys.issuer!==server.issuer)keys=Object.assign(new Map(await Promise.all(((await world.fetch(server.issuer+'/jwks',{from:origin})).body?.keys||[]).filter(jwk=>jwk.kty==='RSA').map(async jwk=>[jwk.kid,await importPublicJWK(jwk)]))),{issuer:server.issuer});
      const key=keys.get(jwt.header.kid);
      if(key&&await verifySignature(key,jwt.chunks,jwt.signature)&&jwt.claims.iss===server.issuer&&(jwt.claims.aud===resource||Array.isArray(jwt.claims.aud)&&jwt.claims.aud.includes(resource))&&jwt.claims.exp>world.now())claims=jwt.claims;
    }catch{}
    if(!claims)return{status:401,headers:{'WWW-Authenticate':challenge(', error="invalid_token"')},body:''};
    const fields=form?Object.fromEntries(form):request.body&&/json/.test(request.headers['content-type']||'')?JSON.parse(request.body):Object.fromEntries(request.url.searchParams);
    const tool=fields.params?.name||fields.tool||'whoami',needed=tools[tool]??'mcp:read',granted=String(claims.scope||'').split(' ');
    server.uses.push({method,tool,scope:claims.scope,cacheControl:request.headers['cache-control'],httpMethod:request.method,body:request.body,url:request.url.href});
    if(!needed.split(' ').every(s=>granted.includes(s)))return{status:403,headers:{'WWW-Authenticate':'Bearer error="insufficient_scope", scope="'+needed+'", resource_metadata="'+resourceMetadata+'"'},body:''};
    // RFC 6750 2.3: a success for a request with the token in the query is private.
    return{status:200,headers:{'Content-Type':'application/json',...(method==='query'?{'Cache-Control':'private'}:{})},body:JSON.stringify({jsonrpc:'2.0',id:fields.id??1,result:{content:[{type:'text',text:JSON.stringify({tool,subject:claims.sub,scope:claims.scope,method})}]}})};
  });
  return server;
}

/** An OpenID relying party at origin: rp-discovery finds the provider (from the
    identifier a person enters, or the issuer it was configured with), the
    relying party registers there and signs the person in with oidc-rp. Routes:
    / (start), /discover (the identifier form), /callback (query or fragment, as
    the callback page's script posts it). */
export async function relyingParty(world,origin,{issuer=null,responseType='id_token token',scope='openid profile email',registration={}}={}) {
  const base=await clientHost(world,origin),{host,answer,processors}=base;
  const sessions=new Map(),rp={origin,host,processors,sessions,registrations:[]};
  const proceed=async(session,discovered)=>{
    // OpenID Connect Dynamic Client Registration at the provider just discovered.
    const configuration=discovered.body.configuration;
    const registered=await world.fetch(configuration.registration_endpoint,{method:'POST',from:origin,verify:true,json:{client_name:'Relying party '+origin,redirect_uris:[origin+'/callback'],response_types:[responseType],grant_types:responseType.includes('code')?['authorization_code','implicit']:['implicit'],token_endpoint_auth_method:'none',application_type:'web',scope,...registration}});
    if(registered.status!==201)return{status:400,headers:{},body:{error:'registration_failed',detail:registered.body}};
    rp.registrations.push(registered.body);
    processors.upstream={issuer:discovered.body.issuer,jwks:configuration.jwks_uri,credential:null};processors.upstreamKeys=null;
    const cfg={origin,issuer:discovered.body.issuer,authorization:configuration.authorization_endpoint,token:configuration.token_endpoint,userinfo:configuration.userinfo_endpoint,jwks:configuration.jwks_uri,clientId:registered.body.client_id,redirectUri:origin+'/callback',responseType,scope,claims:null,acrValues:null,acceptableAcr:null,decryptKeyRef:null,expectEncrypted:false,knownIssuers:[discovered.body.issuer],selfIssued:{authorization:'',registration:{}}};
    const actor=await host.spawn('oidc-rp',{cfg});session.rp=actor;
    return answer(actor,'login',{});
  };
  world.site(origin,async request=>{
    const path=request.url.pathname,id=/(?:^|; )rp=([^;]+)/.exec(request.headers.cookie||'')?.[1];let session=sessions.get(id);
    if(path==='/'){
      const key=processors.random(),actor=await host.spawn('rp-discovery',{cfg:{origin,issuer}});session={discovery:actor,rp:null};sessions.set(key,session);
      const started=await answer(actor,'start',{});
      const result=started.status===200&&started.body?.configuration?await proceed(session,started):started;
      return page(result,'rp='+key+'; HttpOnly; Secure; SameSite=Lax; Path=/');
    }
    if(!session)return{status:401,headers:{},body:'No session'};
    if(path==='/discover'&&request.method==='POST'){
      const fields=new URLSearchParams(request.body);
      const found=await answer(session.discovery,'identifier',{identifier:fields.get('identifier')||'',csrf:fields.get('csrf')||''});
      return page(found.status===200&&found.body?.configuration?await proceed(session,found):found);
    }
    if(path==='/callback'&&session.rp){
      const fragment=request.url.hash.length>1,fields=request.method==='POST'?Object.fromEntries(new URLSearchParams(request.body)):{};
      return page(await answer(session.rp,'callback',{params:{...Object.fromEntries(request.url.searchParams),...(fragment?Object.fromEntries(new URLSearchParams(request.url.hash.slice(1))):{}),...fields,_delivery:fragment?'fragment':request.method==='POST'?'form_post':'query'}}));
    }
    return{status:404,headers:{},body:'Not found'};
  });
  return rp;
}

/** A host's WebFinger endpoint (RFC 7033) that names the OpenID issuer of its accounts. */
export function webfinger(world,origin,issuerOf){
  const asked=[];
  world.site(origin,request=>{
    if(request.url.pathname!=='/.well-known/webfinger')return{status:404,headers:{},body:''};
    const resource=request.url.searchParams.get('resource'),issuer=issuerOf(resource);asked.push({resource,rel:request.url.searchParams.getAll('rel')});
    if(!issuer)return{status:404,headers:{},body:''};
    return{status:200,headers:{'Content-Type':'application/jrd+json'},body:JSON.stringify({subject:resource,links:[{rel:'http://openid.net/specs/connect/1.0/issuer',href:issuer}]})};
  });
  return asked;
}
