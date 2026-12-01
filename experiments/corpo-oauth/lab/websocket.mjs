// MCP over WebSocket in the lab: an alternative transport (MCP authorization,
// "Implementations using alternative transports MUST follow established security
// best practices for their protocol"). The practices are WebSocket's own
// (RFC 6455 10, the security considerations) and the bearer token's (RFC 6750 5):
//
//   TLS        only wss: (RFC 6455 10.6); the client checks the certificate
//              chain before the handshake, as for https
//   origin     the server checks the Origin header of the opening handshake and
//              refuses origins it does not serve (RFC 6455 10.2): a browser page
//              elsewhere cannot open a connection in its user's name
//   tokens     the access token goes in the handshake's Authorization header,
//              never the URL (RFC 6750 2, 5.3); the server validates it as an
//              HTTP resource server would: signature, issuer, audience (its
//              resource, RFC 8707), scope, expiry
//   lifetime   a connection outlives no token: a message after the token expired
//              closes it with 1008 (policy violation), and the client authorizes
//              again and reconnects
//   input      messages are size-limited (1009) and must be JSON-RPC (1007)
//
// The client side is charts/mcp-websocket-client.scxml on its platform
// (urn:corpo:platform socket-open, socket-send, socket-close); the server side is
// simulated here, as the lab simulates other parties.
import {clientHost} from './agents.mjs';
import {importPublicJWK,parts,verifySignature} from './crypto.mjs';

const servers=new WeakMap();
const registry=world=>{if(!servers.has(world))servers.set(world,new Map());return servers.get(world)};

/** An MCP server that speaks only WebSocket at wss://host/mcp, for resource. */
export function websocketServer(world,origin,{issuer,resource=origin+'/mcp',allowedOrigins=[],scope='mcp:read',maxMessageBytes=4096}={}) {
  const host=new URL(origin).host,metadataUrl=origin+'/.well-known/oauth-protected-resource/mcp';
  const server={origin,resource,handshakes:[],closes:[],connections:new Map(),counter:0,keys:null};
  world.site(origin,request=>request.url.pathname==='/.well-known/oauth-protected-resource/mcp'?{status:200,headers:{'Content-Type':'application/json'},body:JSON.stringify({resource,authorization_servers:[issuer],scopes_supported:[scope],bearer_methods_supported:['header']})}:{status:404,headers:{},body:'Not found'});
  const challenge=error=>'Bearer resource_metadata="'+metadataUrl+'"'+(error?', error="'+error+'"':'');
  // Why a token is not accepted, or null when it is: as an HTTP resource server checks one.
  async function problem(token) {
    try{
      const {chunks,header,claims,signature}=parts(token);
      if(header.alg!=='RS256')return 'algorithm '+header.alg;
      if(!server.keys||!server.keys.has(header.kid))server.keys=new Map(await Promise.all(((await world.fetch(issuer+'/jwks',{from:origin})).body?.keys||[]).filter(jwk=>jwk.kty==='RSA').map(async jwk=>[jwk.kid,await importPublicJWK(jwk)])));
      const key=server.keys.get(header.kid);
      if(!key||!await verifySignature(key,chunks,signature))return 'signature';
      const audiences=Array.isArray(claims.aud)?claims.aud:[claims.aud];
      if(claims.iss!==issuer)return 'issuer';
      if(!audiences.includes(resource))return 'audience';
      if(!(claims.exp>world.now()))return 'expired';
      if(!String(claims.scope||'').split(' ').includes(scope))return 'scope';
      return null;
    }catch(error){return 'malformed: '+error.message}
  }
  const claimsOf=token=>parts(token).claims;
  server.handshake=async({url,headers,from})=>{
    const target=new URL(url),record={from,url,origin:headers.origin,authorization:!!headers.authorization};server.handshakes.push(record);
    const refuse=(status,reason,extra={})=>{record.status=status;record.reason=reason;world.trace({kind:'websocket',party:origin,from,status,reason});return{status,reason,headers:extra}};
    // RFC 6750 2, 5.3: a token in the URL is refused, whatever else comes.
    if(target.searchParams.has('access_token'))return refuse(400,'token in the URL');
    // RFC 6455 10.2: "servers ... SHOULD verify the |Origin| field"; a browser always sends one.
    if(headers.origin!==undefined&&!allowedOrigins.includes(headers.origin))return refuse(403,'origin '+headers.origin+' not allowed');
    const token=/^Bearer ([A-Za-z0-9._~+/-]+=*)$/.exec(headers.authorization||'')?.[1];
    if(!token)return refuse(401,'no bearer token',{'WWW-Authenticate':challenge()});
    const rejected=await problem(token);
    if(rejected)return refuse(401,'invalid token ('+rejected+')',{'WWW-Authenticate':challenge('invalid_token')});
    const claims=claimsOf(token);
    const id='ws-'+(++server.counter);server.connections.set(id,{claims,from});record.status=101;
    world.trace({kind:'websocket',party:origin,from,status:101,connection:id});
    return{status:101,id};
  };
  server.message=async(id,text)=>{
    const connection=server.connections.get(id);if(!connection)return{closed:true,code:1006,reason:'no such connection'};
    const close=(code,reason)=>{server.connections.delete(id);server.closes.push({id,code,reason});world.trace({kind:'websocket',party:origin,connection:id,closed:code,reason});return{closed:true,code,reason}};
    if(new TextEncoder().encode(text).length>maxMessageBytes)return close(1009,'message too big');
    // The token that opened the connection bounds it.
    if(!(connection.claims.exp>world.now()))return close(1008,'token expired');
    let message;try{message=JSON.parse(text)}catch{return close(1007,'not JSON')}
    if(!message||message.jsonrpc!=='2.0'||typeof message.method!=='string')return close(1007,'not JSON-RPC');
    return{message:{jsonrpc:'2.0',id:message.id??null,result:{content:[{type:'text',text:'Hello '+connection.claims.sub+' over WebSocket'}]}}};
  };
  server.close=id=>{server.connections.delete(id)};
  registry(world).set(host,server);
  return server;
}

/** The platform of a WebSocket client: wss only, the certificate checked, then the
    server's handshake. options.origin: the Origin a browser would add. */
function socketPlatform(world,name,{origin=null}={}) {
  const sockets=new Map();
  return{async perform(event,d) {
    if(event==='socket-open'){
      let target;try{target=new URL(d.url)}catch{return['socket-open.ok',{ok:false,reason:'not a URL'}]}
      if(target.protocol!=='wss:'){world.trace({kind:'client-refused',party:name,url:d.url,reason:'not wss'});return['socket-open.ok',{ok:false,reason:'not wss'}]}
      const problem=world.certificateProblem(new URL('https://'+target.host));
      if(problem){world.trace({kind:'tls-refused',from:name,to:target.host,reason:problem});return['socket-open.ok',{ok:false,reason:'TLS: '+problem}]}
      const server=registry(world).get(target.host);
      if(!server)return['socket-open.ok',{ok:false,reason:'connection refused'}];
      const headers={...Object.fromEntries(Object.entries(d.headers||{}).map(([k,v])=>[k.toLowerCase(),v])),...(origin?{origin}:{})};
      const reply=await server.handshake({url:target.href,headers,from:name});
      if(reply.status!==101)return['socket-open.ok',{ok:false,status:reply.status,reason:reply.reason,...(reply.headers?.['WWW-Authenticate']?{challenge:reply.headers['WWW-Authenticate']}:{})}];
      sockets.set(reply.id,server);return['socket-open.ok',{ok:true,id:reply.id}];
    }
    if(event==='socket-send'){
      const server=sockets.get(d.id);if(!server)return['socket-send.ok',{closed:true,code:1006,reason:'not open'}];
      const reply=await server.message(d.id,JSON.stringify(d.message));
      if(reply.closed)sockets.delete(d.id);
      return['socket-send.ok',reply];
    }
    if(event==='socket-close'){sockets.get(d.id)?.close(d.id);sockets.delete(d.id);return['socket-close.ok',{}]}
    throw Error('Unsupported platform request '+event);
  }};
}

/** An MCP client at origin that reaches server over WebSocket with a token of
    issuer (client credentials: a confidential client acting for itself). */
export async function websocketAgent(world,origin,{issuer,server,resourceMetadata,scope='mcp:read',browserOrigin=null}={}) {
  const registered=await world.fetch(issuer+'/register',{method:'POST',from:origin,json:{client_name:origin,grant_types:['client_credentials'],token_endpoint_auth_method:'client_secret_basic',scope}});
  if(registered.status!==201)throw Error('The agent could not register: '+JSON.stringify(registered.body));
  const base=await clientHost(world,origin,{platform:socketPlatform(world,origin,{origin:browserOrigin})});
  const cfg={server,resourceMetadata,clientId:registered.body.client_id,clientSecret:registered.body.client_secret,scope};
  const actor=await base.host.spawn('mcp-websocket-client',{cfg});await base.host.idle();
  return{origin,cfg,actor,host:base.host,processors:base.processors,
    call:(tool='whoami',options={})=>base.answer(actor,'call',{tool,...options}),
    requests:()=>world.events.filter(e=>e.kind==='request'&&e.from===origin)};
}
