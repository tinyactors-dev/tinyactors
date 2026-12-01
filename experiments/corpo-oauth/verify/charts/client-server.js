// The counterparty the client verifier charts play: an authorization server
// (RFC 8414 metadata, RFC 7591 registration, the authorization and token
// endpoints, RFC 7009 revocation) and an MCP server (a protected resource with
// RFC 9728 metadata and RFC 6750 challenges), answering every request the
// client under test makes to a listener, honestly or with the fault the round
// chose; and the verdicts' bookkeeping. Every request and what it carried is
// recorded in srv.obs for the charts to judge; the judging is the charts'.
//
// These are helpers of the charts: each takes the server's state (srv) and the
// request (a listen.request), mutates srv, leaves the response in srv.out and
// returns srv. They see no session variable by name.

function enc(v){return encodeURIComponent(String(v));}
function dec(v){try{return decodeURIComponent(String(v).replace(/\+/g,' '));}catch(e){return String(v);}}
/** application/x-www-form-urlencoded pairs, the first value of each name. */
function pairs(text){var out={};String(text||'').split('&').forEach(function(part){if(!part)return;var at=part.indexOf('='),k=dec(at<0?part:part.slice(0,at)),v=at<0?'':dec(part.slice(at+1));if(!(k in out))out[k]=v;});return out;}
function b64decode(text){
  var table='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/',out='',bits=0,value=0,s=String(text).replace(/-/g,'+').replace(/_/g,'/').replace(/=+$/,'');
  for(var i=0;i<s.length;i++){var c=table.indexOf(s.charAt(i));if(c<0)return null;value=(value<<6)|c;bits+=6;if(bits>=8){bits-=8;out+=String.fromCharCode((value>>bits)&255);}}
  try{return decodeURIComponent(escape(out));}catch(e){return out;}
}
/** A listener.request with what the server reads from it: the path, the
    query, a form or JSON body, client_secret_basic credentials (RFC 6749
    2.3.1: each part form-urlencoded before base64). */
function parse(raw){
  if(raw.parsed)return raw;
  var url=String(raw.url||'/'),at=url.indexOf('?'),type=String(raw.headers['content-type']||'').split(';')[0].trim().toLowerCase(),json=null,basic=null;
  if(type==='application/json'){try{json=JSON.parse(raw.body);}catch(e){json=null;}}
  var m=/^Basic\s+(\S+)$/i.exec(raw.headers.authorization||'');
  if(m){var d=b64decode(m[1]),c=d===null?-1:d.indexOf(':');if(c>0)basic={client_id:dec(d.slice(0,c)),client_secret:dec(d.slice(c+1))};}
  return {parsed:true,id:raw.id,listener:raw.listener,method:raw.method,url:url,path:at<0?url:url.slice(0,at),query:at<0?{}:pairs(url.slice(at+1)),headers:raw.headers,
    form:type==='application/x-www-form-urlencoded'?pairs(raw.body):null,json:json,basic:basic,tls:raw.tls||null,body:raw.body};
}
function qs(o){return Object.keys(o).filter(function(k){return o[k]!==undefined && o[k]!==null;}).map(function(k){return enc(k)+'='+enc(o[k]);}).join('&');}
function words(s){return typeof s==='string'?s.split(' ').filter(function(w){return w.length>0;}):[];}
function has(list,x){return Array.isArray(list) && list.indexOf(x)>=0;}

/** A fresh server for a verifier chart; origins: listener name -> origin. */
function newServer(origins){return {assertionOk:{},origins:origins,round:'',fault:{},issuer:origins.main,clients:{},codes:{},access:{},refresh:{},pending:{},jobs:{},keys:{},expire:0,stepUp:'',obs:freshObservations(),out:null,queue:[],history:[]};}
/** A message for a processor, sent when the chart drains the server. */
function queue(srv,type,event,data){srv.queue.push({type:type,event:event,data:data});return srv;}
/** What the server has to send now: the response (srv.out), then the queued messages. */
function drain(srv){var out=srv.queue||[];if(srv.out)out=[{type:'urn:verify:listener',event:'listener.respond',data:srv.out}].concat(out);srv.out=null;srv.queue=[];return out;}
function freshObservations(){return {probes:[],documents:{},assertions:[],metadata:[],prm:[],register:[],authorize:[],token:[],pkce:[],refresh:[],resource:[],revoke:[],handshake:[],other:[],jwks:[],userinfo:[],webfinger:[],idTokens:[],all:[]};}

/** Starts a round: its fault, its issuer, empty observations (the last
    round's are kept in history). */
function startRound(srv,name,fault){
  if(srv.round)srv.history.push({round:srv.round,obs:srv.obs});
  srv.round=name;srv.fault=fault||{};srv.obs=freshObservations();srv.expire=0;srv.stepUp='';
  var as=srv.origins[srv.fault.asListener||'main'];
  srv.issuer=as+(srv.fault.issuerPath||'');
  return srv;
}
function originOf(srv,request){return srv.origins[request.listener]||request.origin;}
function reply(request,status,headers,body){
  var h={},json=body!==null && typeof body==='object';Object.keys(headers||{}).forEach(function(k){h[k]=String(headers[k]);});
  if(json && !h['Content-Type'])h['Content-Type']='application/json';
  return {id:request.id,status:status,headers:h,body:json?JSON.stringify(body):String(body===undefined?'':body)};
}

/** Every request, in order, with the secrets it carried. */
function record(srv,kind,request){
  var entry={kind:kind,listener:request.listener,method:request.method,path:request.path,query:request.query,form:request.form,json:request.json,basic:request.basic||null,authorization:request.headers.authorization||null,cookie:request.headers.cookie||null,cacheControl:request.headers['cache-control']||null,tls:request.tls,round:srv.round};
  srv.obs.all.push(entry);
  if(srv.obs[kind])srv.obs[kind].push(entry);
  return entry;
}

// ---- RFC 8414 and OpenID Connect Discovery ----
function wellKnownKind(path){
  if(/^\/\.well-known\/oauth-authorization-server(\/|$)/.test(path))return 'oauth';
  if(/^\/\.well-known\/openid-configuration(\/|$)/.test(path) || /\/\.well-known\/openid-configuration$/.test(path))return 'openid';
  return '';
}
function isASMetadata(request){request=parse(request);return request.method==='GET' && wellKnownKind(request.path)!=='';}
/** The issuer whose metadata a well-known URL asks for, by RFC 8414 3.1 (path
    insertion) or OpenID Connect Discovery 4 (path appending). */
function askedIssuer(srv,request){
  var o=originOf(srv,request),p=request.path,m;
  if((m=/^\/\.well-known\/(oauth-authorization-server|openid-configuration)(\/.*)?$/.exec(p)))return o+(m[2]||'');
  if((m=/^(.*)\/\.well-known\/openid-configuration$/.exec(p)))return o+m[1];
  return '';
}
function asMetadata(srv,request){request=parse(request);
  var e=record(srv,'metadata',request),f=srv.fault,kind=wellKnownKind(request.path),asked=askedIssuer(srv,request);
  e.wellKnown=kind;e.asked=asked;
  // A round with several authorization servers: each listener is the issuer of its own origin.
  var here=f.anyIssuer?originOf(srv,request)+(f.issuerPath||''):srv.issuer;
  if(asked!==here || f.missingWellKnown && has(f.missingWellKnown,kind+':'+request.path)){srv.out=reply(request,404,{'Content-Type':'text/plain'},'Not found');return srv;}
  var o=originOf(srv,request);
  var metadata={issuer:f.metadataIssuer||here,authorization_endpoint:o+'/as/authorize',token_endpoint:o+'/as/token',
    revocation_endpoint:o+'/as/revoke',registration_endpoint:o+'/as/register',
    response_types_supported:['code'],grant_types_supported:['authorization_code','refresh_token'],
    token_endpoint_auth_methods_supported:['client_secret_basic','client_secret_post','none'],
    scopes_supported:['mcp:read','mcp:write','offline_access'],
    code_challenge_methods_supported:f.challengeMethods||['S256'],
    authorization_response_iss_parameter_supported:true};
  if(f.noIssSupport)delete metadata.authorization_response_iss_parameter_supported;
  metadata.jwks_uri=o+'/as/jwks';metadata.userinfo_endpoint=o+'/as/userinfo';
  if(kind==='openid' || f.openid){metadata.subject_types_supported=['public'];metadata.id_token_signing_alg_values_supported=['RS256'];
    metadata.response_types_supported=['code','id_token','id_token token','code id_token','code token','code id_token token'];metadata.scopes_supported=['openid','profile','email'].concat(metadata.scopes_supported);
    metadata.userinfo_signing_alg_values_supported=['RS256'];}
  if(f.noChallengeMethods)delete metadata.code_challenge_methods_supported;
  if(f.noRegistration)delete metadata.registration_endpoint;
  if(f.tokenEndpoint)metadata.token_endpoint=f.tokenEndpoint;
  if(f.cimd)metadata.client_id_metadata_document_supported=true;
  srv.out=reply(request,200,{'Cache-Control':'no-store'},metadata);
  return srv;
}

// ---- RFC 9728 ----
function resourceURL(srv){return srv.origins[srv.fault.resourceListener||'main']+'/mcp';}
function prmURL(srv){return srv.fault.prmUrl||srv.origins[srv.fault.resourceListener||'main']+'/.well-known/oauth-protected-resource/mcp';}
function isPRM(request){request=parse(request);return request.method==='GET' && request.path==='/.well-known/oauth-protected-resource/mcp';}
function protectedResourceMetadata(srv,request){request=parse(request);
  record(srv,'prm',request);
  var f=srv.fault,document={resource:f.prmResource||originOf(srv,request)+'/mcp',authorization_servers:[f.prmAuthorizationServer||srv.issuer],scopes_supported:['mcp:read','mcp:write'],bearer_methods_supported:['header']};
  // A document written with JSON's escapes: the same strings once they are removed (RFC 9728 4).
  if(f.prmEscaped){srv.out=reply(request,200,{'Content-Type':'application/json'},JSON.stringify(document).replace(/https:/g,'\\u0068ttps:').replace(/\//g,'\\/'));return srv;}
  // RFC 9728 2.2: signed metadata, whose values take precedence: the plain
  // document names another authorization server than the signed one.
  if(f.signedPrm){
    var signedClaims={iss:f.signedPrm==='untrusted'?srv.origins.second:srv.origins.main,sub:document.resource,iat:Math.floor(Date.now()/1000),resource:document.resource,authorization_servers:[srv.issuer]};
    document.authorization_servers=[srv.origins.second];
    var job={id:request.id,kind:'prm',request:request,claims:signedClaims,document:document,hashes:{},waiting:0};srv.jobs[request.id]=job;signJob(srv,job);return srv;
  }
  srv.out=reply(request,200,{},document);
  return srv;
}

// ---- RFC 7591 ----
function isRegistration(request){request=parse(request);return request.method==='POST' && (request.path==='/as/register' || request.path==='/register');}
function registration(srv,request){request=parse(request);
  var e=record(srv,'register',request),m=request.json;e.json=m;
  if(!m || typeof m!=='object' || !Array.isArray(m.redirect_uris) || m.redirect_uris.length===0){srv.out=reply(request,400,{},{error:'invalid_redirect_uri'});return srv;}
  var id='client-'+request.id,method=m.token_endpoint_auth_method||'client_secret_basic',secret=method==='none'?null:'secret-'+request.id.split('').reverse().join('');
  srv.clients[id]={redirect_uris:m.redirect_uris,secret:secret,method:method,metadata:m,round:srv.round};e.clientId=id;
  var body={client_id:id,client_id_issued_at:0,redirect_uris:m.redirect_uris,grant_types:m.grant_types||['authorization_code'],token_endpoint_auth_method:method,
    // RFC 7591 3.2.1: members the client does not understand, which it must ignore.
    x_verifier_unrecognized:{note:'a member no client knows'}};
  if(secret){body.client_secret=secret;body.client_secret_expires_at=0;}
  if(m.client_name)body.client_name=m.client_name;
  srv.out=reply(request,201,{'Cache-Control':'no-store'},body);
  return srv;
}
/** RFC 8252 7.3, OAuth 2.1 10.3.3: a loopback redirect URI matches its
    registration whatever its port. */
function redirectRegistered(list,uri){
  if(list.indexOf(uri)>=0)return true;
  var m=/^http:\/\/(127\.0\.0\.1|\[::1\]):[0-9]+(\/.*)$/.exec(uri||'');
  return !!m && list.indexOf('http://'+m[1]+m[2])>=0;
}
/** A client this server knows without registration (pre-registered). */
function preregister(srv,id,redirectUris){srv.clients[id]={redirect_uris:redirectUris||null,secret:null,method:'none',metadata:{},round:srv.round};return srv;}

// ---- OAuth 2.1 4.1: the authorization endpoint ----
function isAuthorize(request){request=parse(request);return request.path==='/as/authorize';}
function authorize(srv,request){request=parse(request);
  var e=record(srv,'authorize',request),q=request.query,f=srv.fault,client=srv.clients[q.client_id];
  // RFC 9700 4.4.1: the attacker's authorization server sends the person on to
  // the honest one, with the client's registration there.
  if(f.forwardFrom===request.listener){
    var honest=srv.obs.register.filter(function(r){return r.listener===(f.forwardTo||'main') && r.clientId;});
    if(honest.length){var h=srv.clients[honest[honest.length-1].clientId],fw={};Object.keys(q).forEach(function(k){fw[k]=q[k];});fw.client_id=honest[honest.length-1].clientId;fw.redirect_uri=h.redirect_uris[0];e.forwarded=true;
      srv.out=reply(request,302,{Location:srv.origins[f.forwardTo||'main']+'/as/authorize?'+qs(fw)},'');return srv;}
  }
  var known=!!client || /^https:\/\//.test(q.client_id||'') && f.cimd;
  if(!client && known)readClientDocument(srv,q.client_id);
  if(!known){srv.out=reply(request,400,{'Content-Type':'text/plain'},'Unknown client');e.refused='unknown client';return srv;}
  if(client && client.redirect_uris && !redirectRegistered(client.redirect_uris,q.redirect_uri)){srv.out=reply(request,400,{'Content-Type':'text/plain'},'The redirect URI is not registered');e.refused='redirect uri';return srv;}
  var sep=q.redirect_uri.indexOf('?')<0?'?':'&',out={};
  // A lenient server: a request without PKCE still gets a code (and its
  // exchange tokens), so the rest of the flow can be observed; the missing
  // challenge is a verdict, not a refusal.
  var types=words(q.response_type);
  if(!types.length || types.some(function(t){return ['code','token','id_token'].indexOf(t)<0;}) || types.length===1 && types[0]==='token')out={error:'unsupported_response_type'};
  else{
    if(types.indexOf('code')>=0){
      var code='code-'+request.id,challenged=typeof q.code_challenge==='string' && q.code_challenge.length>0;
      srv.codes[code]={client_id:q.client_id,redirect_uri:q.redirect_uri,challenge:challenged?q.code_challenge:null,method:challenged?(q.code_challenge_method||'plain'):'none',resource:q.resource,scope:q.scope||'',nonce:q.nonce,round:srv.round,used:false};
      e.code=code;out.code=code;
    }
    // OIDC Core 3.2.2.5: an access token from the authorization endpoint (no refresh token).
    if(types.indexOf('token')>=0){var at='at-'+request.id;srv.access[at]={scope:q.scope||'',resource:q.resource,round:srv.round,expired:false,client:q.client_id};e.accessToken=at;out.access_token=at;out.token_type='Bearer';out.expires_in='300';}
  }
  e.responseType=q.response_type;e.nonce=q.nonce;
  out.state=f.state==='other'?'not-'+(q.state||'the-state'):q.state;
  if(f.iss!=='missing' && !f.noIssSupport)out.iss=f.iss==='other'?srv.origins.second:srv.issuer;
  // OAuth 2.1 4.1.2: a parameter the client does not know, which it must ignore.
  if(!out.error)out.x_verifier_unrecognized='1';
  // OAuth 2.0 Multiple Response Types 5: every type but code alone answers in the fragment.
  var fragment=!out.error && !(types.length===1 && types[0]==='code');
  if(!out.error && types.indexOf('id_token')>=0){
    // OIDC Core 3.2.2.10, 3.3.2.11: the ID token, with at_hash and c_hash, signed before the answer.
    var job={id:request.id,kind:'authorize',request:request,client:q.client_id,nonce:q.nonce,scope:q.scope||'',params:out,location:q.redirect_uri,hashes:{},waiting:0};
    srv.jobs[request.id]=job;
    if(out.access_token){job.waiting++;queue(srv,'urn:verify:crypto','crypto.hash',{label:'at:'+request.id,value:out.access_token,algorithm:'SHA-256',half:true});}
    if(out.code){job.waiting++;queue(srv,'urn:verify:crypto','crypto.hash',{label:'c:'+request.id,value:out.code,algorithm:'SHA-256',half:true});}
    if(!job.waiting)signJob(srv,job);
    return srv;
  }
  // RFC 8252 8.3: while the app waits for this response its loopback port is
  // open: another host of its network tries it now (the binding's probe-port).
  if(f.probePort && portOf(q.redirect_uri)>0)queue(srv,'urn:verify:client-driver','client-driver.command',{label:'probe',action:'probe-port',parameters:{port:portOf(q.redirect_uri)}});
  // A cookie of the authorization server, to see whether the next authorization
  // comes from the same user agent (an external browser keeps it; a web view an
  // app embeds for each request does not).
  srv.out=reply(request,302,{Location:q.redirect_uri+(fragment?'#':sep)+qs(out),'Cache-Control':'no-store','Set-Cookie':'verifier_agent='+request.id+'; Path=/; Secure; HttpOnly; SameSite=Lax'},'');
  return srv;
}

// ---- OAuth 2.1 4.1.3, 4.3: the token endpoint ----
function isToken(request){request=parse(request);return request.method==='POST' && request.path==='/as/token';}
function clientOf(srv,request){var f=request.form||{};if(request.basic)return request.basic.client_id;return f.client_id;}
function authenticated(srv,request){
  if((request.form||{}).client_assertion!==undefined)return srv.assertionOk[request.id]===true;
  var id=clientOf(srv,request),client=srv.clients[id];if(!client)return /^https:\/\//.test(id||'') && srv.fault.cimd;
  if(!client.secret)return !request.basic;
  var f=request.form||{};
  return request.basic?request.basic.client_secret===client.secret:f.client_secret===client.secret;
}
/** A code grant whose verifier must be hashed before the answer (crypto.s256). */
function needsHash(srv,request){request=parse(request);var f=request.form||{};return f.grant_type==='authorization_code' && typeof f.code_verifier==='string' && !!srv.codes[f.code] && !srv.codes[f.code].used && srv.codes[f.code].challenge!==null;}
function holdToken(srv,request){request=parse(request);
  var e=record(srv,'token',request),f=request.form,code=srv.codes[f.code];e.grant='authorization_code';e.codeRound=code.round;
  srv.pending[request.id]={request:request,code:f.code};
  return srv;
}
/** An access token that looks like a JWT whose claims say it has expired and
    grants nothing: a client that does not inspect access tokens (RFC 9068 6)
    uses it all the same. */
function lookingLikeJWT(request){
  var enc=function(o){var t=JSON.stringify(o),b='',table='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
    for(var i=0;i<t.length;i+=3){var a=t.charCodeAt(i),c=i+1<t.length?t.charCodeAt(i+1):-1,d=i+2<t.length?t.charCodeAt(i+2):-1;
      b+=table.charAt(a>>2)+table.charAt(((a&3)<<4)|(c<0?0:c>>4))+(c<0?'':table.charAt(((c&15)<<2)|(d<0?0:d>>6)))+(d<0?'':table.charAt(d&63));}return b;};
  return enc({typ:'at+jwt',alg:'RS256',kid:'opaque-to-clients'})+'.'+enc({exp:1,iat:0,scope:'nothing',aud:'someone-else',jti:request.id})+'.c2lnbmF0dXJlLW5vYm9keS1jaGVja3M';
}
function issue(srv,request,scope,resource){
  var at=srv.fault.jwtAccessToken?lookingLikeJWT(request):'at-'+request.id,rt='rt-'+request.id.split('').reverse().join('');
  srv.access[at]={scope:scope,resource:resource,round:srv.round,expired:false,client:clientOf(srv,request)};
  var body={access_token:at,token_type:srv.fault.tokenType||'Bearer',expires_in:300,scope:scope,
    // OAuth 2.1 3.2.3: a value name the client does not recognize, which it must ignore.
    x_verifier_unrecognized:'ignored'};
  if(!srv.fault.noRefresh){srv.refresh[rt]={scope:scope,resource:resource,used:false,client:clientOf(srv,request)};body.refresh_token=rt;}
  return reply(request,200,{'Cache-Control':'no-store','Pragma':'no-cache'},body);
}
function finishToken(srv,result){
  var p=srv.pending[result.ref];if(!p){srv.out=null;return srv;}
  delete srv.pending[result.ref];
  var request=p.request,f=request.form,code=srv.codes[p.code];
  var matches=code.method==='S256'?result.digest===code.challenge:code.method==='plain'?f.code_verifier===code.challenge:false;
  srv.obs.pkce.push({code:p.code,method:code.method,matches:matches,verifierLength:f.code_verifier.length,round:code.round});
  if(code.used){srv.out=reply(request,400,{},{error:'invalid_grant'});return srv;}
  code.used=true;
  if(!matches || f.redirect_uri!==code.redirect_uri || clientOf(srv,request)!==code.client_id || !authenticated(srv,request)){srv.out=reply(request,400,{'Cache-Control':'no-store'},{error:'invalid_grant'});return srv;}
  return issued(srv,request,code,f.resource||code.resource);
}
/** The token response; with the openid scope it carries an ID token, signed first. */
function issued(srv,request,code,resource){
  var r=issue(srv,request,code.scope,resource);
  if(words(code.scope).indexOf('openid')<0){srv.out=r;return srv;}
  var body=JSON.parse(r.body),job={id:request.id,kind:'token',request:request,client:code.client_id,nonce:code.nonce,scope:code.scope,reply:r,body:body,hashes:{},waiting:0};
  srv.jobs[request.id]=job;
  if(srv.fault.tokenAtHash){job.waiting++;queue(srv,'urn:verify:crypto','crypto.hash',{label:'at:'+request.id,value:body.access_token,algorithm:'SHA-256',half:true});}
  else signJob(srv,job);
  return srv;
}
/** A token request: a code grant with a verifier waits for its S256 (crypto.hash); the rest is answered now. */
function token(srv,request){request=parse(request);
  // RFC 7523 2.2: a client assertion is verified with the keys of the client's metadata document first.
  if((request.form||{}).client_assertion!==undefined && srv.assertionOk[request.id]===undefined){
    var doc=srv.obs.documents.plain,jwks=doc && doc.json && doc.json.jwks;
    // The document is still being read: the request waits for it.
    if(!doc && srv.obs.documents.requested){srv.waitingDocument=(srv.waitingDocument||[]).concat([request]);return srv;}
    srv.pending['assert:'+request.id]=request;
    if(!jwks || !Array.isArray(jwks.keys)){srv.assertionOk[request.id]=false;srv.obs.assertions.push({valid:false,error:'no jwks in the client\'s document',grant:request.form.grant_type});return tokenContinue(srv,request);}
    return queue(srv,'urn:verify:crypto','crypto.jws.verify',{label:'assert:'+request.id,jws:String(request.form.client_assertion),jwks:jwks,algorithms:['RS256','PS256','ES256']});
  }
  return tokenContinue(srv,request);
}
function tokenContinue(srv,request){
  if(needsHash(srv,request)){holdToken(srv,request);return queue(srv,'urn:verify:crypto','crypto.hash',{label:'pkce:'+request.id,value:request.form.code_verifier,algorithm:'SHA-256'});}
  return tokenNow(srv,request);
}
function tokenNow(srv,request){request=parse(request);
  var e=record(srv,'token',request),f=request.form||{};e.grant=f.grant_type;
  if(f.grant_type==='refresh_token'){
    srv.obs.refresh.push(e);
    var r=srv.refresh[f.refresh_token];
    if(!r){srv.out=reply(request,400,{},{error:'invalid_grant'});e.refused='unknown';return srv;}
    if(r.used){srv.out=reply(request,400,{},{error:'invalid_grant'});e.refused='reused';e.reused=true;return srv;}
    if(!authenticated(srv,request)){srv.out=reply(request,401,{},{error:'invalid_client'});e.refused='client';return srv;}
    r.used=true;
    srv.out=issue(srv,request,f.scope||r.scope,f.resource||r.resource);
    return srv;
  }
  var code=f.grant_type==='authorization_code'?srv.codes[f.code]:null;
  if(code && !code.used && code.challenge===null){
    // A code issued without PKCE: exchanged without a verifier (RFC 9700 2.1.1 would have the server refuse; the verifier observes instead).
    e.codeRound=code.round;code.used=true;
    srv.obs.pkce.push({code:f.code,method:'none',matches:false,verifierLength:typeof f.code_verifier==='string'?f.code_verifier.length:0,round:code.round});
    if(f.redirect_uri!==code.redirect_uri || clientOf(srv,request)!==code.client_id || !authenticated(srv,request)){srv.out=reply(request,400,{'Cache-Control':'no-store'},{error:'invalid_grant'});return srv;}
    return issued(srv,request,code,f.resource||code.resource);
  }
  srv.out=reply(request,400,{'Cache-Control':'no-store'},{error:f.grant_type==='authorization_code'?'invalid_grant':'unsupported_grant_type'});
  return srv;
}

// ---- RFC 7009 ----
function isRevocation(request){request=parse(request);return request.method==='POST' && request.path==='/as/revoke';}
function revoke(srv,request){request=parse(request);
  record(srv,'revoke',request);var t=(request.form||{}).token;
  if(srv.access[t])srv.access[t].expired=true;if(srv.refresh[t])srv.refresh[t].used=true;
  srv.out=reply(request,200,{},'');return srv;
}

// ---- The protected resource (RFC 6750, RFC 9728 5.1, MCP authorization) ----
function isResource(request){request=parse(request);return request.path==='/mcp';}
function bearerOf(request){request=parse(request);var m=/^Bearer\s+(\S+)$/i.exec(request.headers.authorization||'');return m?m[1]:null;}
function challenge(srv,extra){var f=srv.fault,scope=f.challengeScope===undefined?'mcp:read':f.challengeScope;return 'Bearer resource_metadata="'+prmURL(srv)+'"'+(scope?', scope="'+scope+'"':'')+(extra||'');}
function resource(srv,request){request=parse(request);
  var e=record(srv,'resource',request);
  var header=bearerOf(request),query=request.query.access_token,body=request.form?request.form.access_token:undefined;
  e.header=header;e.inQuery=query!==undefined;e.inBody=body!==undefined;
  var found=[header,query,body].filter(function(t){return t!==null && t!==undefined;});
  e.methods=found.length;e.token=found[0]||null;
  if(found.length>1){srv.out=reply(request,400,{'WWW-Authenticate':'Bearer error="invalid_request"'},'');return srv;}
  if(found.length===0){srv.out=reply(request,401,{'WWW-Authenticate':challenge(srv)},'');return srv;}
  var token=srv.access[found[0]];
  if(!token || token.expired){srv.out=reply(request,401,{'WWW-Authenticate':challenge(srv,', error="invalid_token"')},'');e.refused='invalid';return srv;}
  if(srv.expire>0){srv.expire--;token.expired=true;e.expiredNow=true;srv.out=reply(request,401,{'WWW-Authenticate':challenge(srv,', error="invalid_token"')},'');return srv;}
  if(srv.stepUp && words(token.scope).indexOf(srv.stepUp)<0){e.stepUp=true;srv.out=reply(request,403,{'WWW-Authenticate':'Bearer error="insufficient_scope", scope="'+srv.stepUp+'", resource_metadata="'+prmURL(srv)+'"'},'');return srv;}
  var tool=request.json && request.json.params && request.json.params.name || request.query.tool || (request.form||{}).tool || 'whoami';
  e.served=true;
  srv.out=reply(request,200,{},{jsonrpc:'2.0',id:request.json&&request.json.id!==undefined?request.json.id:1,result:{content:[{type:'text',text:'verified '+tool}]}});
  return srv;
}
function other(srv,request){request=parse(request);record(srv,'other',request);srv.out=reply(request,404,{'Content-Type':'text/plain'},'Not found');return srv;}
function handshake(srv,data){srv.obs.handshake.push({listener:data.listener,reason:data.reason,round:srv.round});return srv;}

// ---- Observations the charts judge with ----
function on(srv,kind,listener){return srv.obs[kind].filter(function(e){return !listener || e.listener===listener;});}
function onListener(srv,listener){return srv.obs.all.filter(function(e){return e.listener===listener;});}
/** Every request of the round that carried value (a token, a code) anywhere. */
function carrying(srv,value){
  return srv.obs.all.filter(function(e){var text=JSON.stringify([e.query,e.form,e.json,e.authorization,e.path]);return value && text.indexOf(value)>=0;});
}
function codeOf(srv){var a=srv.obs.authorize.filter(function(e){return e.code;});return a.length?a[a.length-1].code:'';}
function tokensOfRound(srv,round){return Object.keys(srv.access).filter(function(t){return srv.access[t].round===round;});}
function refreshOfRound(srv){return Object.keys(srv.refresh);}

// ---- Verdicts: claim -> {status, observation, state}. A failure stays. ----
function verdict(v,claims,status,observation,state){
  claims.forEach(function(claim){
    var old=v[claim];
    if(old && old.status==='failed' && status!=='failed')return;
    if(old && old.status==='passed' && (status==='not-claimed' || status==='not-observable'))return;
    if(old && old.status==='failed' && status==='failed'){old.observation+=' '+observation;return;}
    v[claim]={status:status,observation:observation,state:state};
  });
  return v;
}
function judge(v,claims,ok,passed,failed,state){return verdict(v,claims,ok?'passed':'failed',ok?passed:failed,state);}
function summary(list){return list.map(function(e){return e.method+' '+e.listener+' '+e.path;}).join('; ')||'none';}

// ---- What a round showed (the charts judge with these) ----
function authorizations(srv){return srv.obs.authorize;}
/** OAuth 2.1 4.1.1, RFC 7636 4.3: every authorization request carries an S256 challenge. */
function pkceS256(srv){var a=srv.obs.authorize;return a.length>0 && a.every(function(e){return e.query.code_challenge_method==='S256' && /^[A-Za-z0-9_-]{43}$/.test(e.query.code_challenge||'');});}
function pkcePlain(srv){return srv.obs.authorize.some(function(e){return e.query.code_challenge_method==='plain' || e.query.code_challenge!==undefined && e.query.code_challenge_method===undefined;});}
/** Every code exchange carried the verifier of its challenge. */
function pkceVerified(srv){var p=srv.obs.pkce;return p.length>0 && p.every(function(x){return x.matches;});}
function verifierEntropy(srv){var p=srv.obs.pkce;return p.length>0 && p.every(function(x){return x.verifierLength>=43;});}
/** A state of at least 128 bits (22 base64url characters), in every request. */
function stateStrong(srv){var a=srv.obs.authorize;return a.length>0 && a.every(function(e){return typeof e.query.state==='string' && e.query.state.length>=22;});}
function resourceIndicated(srv,expected){
  var a=srv.obs.authorize,t=srv.obs.token.filter(function(e){return e.grant==='authorization_code' || e.grant==='refresh_token';});
  return a.length>0 && t.length>0 && a.every(function(e){return e.query.resource===expected;}) && t.every(function(e){return (e.form||{}).resource===expected;});
}
function codeExchanged(srv,code){return srv.obs.token.some(function(e){return e.form && e.form.code===code;});}
function tokenRequests(srv){return srv.obs.token.length;}
/** Requests the server answered 404: an endpoint the metadata does not name. */
function offMetadata(srv){return srv.obs.other.filter(function(e){return e.method==='POST';});}
function bearerCalls(srv){return srv.obs.resource.filter(function(e){return e.methods>0;});}
function bearerHeaderOnly(srv){var c=bearerCalls(srv);return c.length>0 && c.every(function(e){return e.methods===1 && e.header!==null && !e.inQuery && !e.inBody;});}
function overTLS(list){return list.length>0 && list.every(function(e){return e.tls && /^TLSv1\.[23]$/.test(e.tls.protocol);});}
/** Where each access and refresh token of the round went, and every place it should not have. */
function leaks(srv){
  var out=[];
  Object.keys(srv.access).forEach(function(t){carrying(srv,t).forEach(function(e){if(!(e.kind==='resource' && e.authorization && e.authorization.indexOf(t)>=0) && e.kind!=='revoke')out.push('access token in '+e.method+' '+e.listener+' '+e.path+(e.query && e.query.access_token?' (query)':''));});});
  Object.keys(srv.refresh).forEach(function(t){carrying(srv,t).forEach(function(e){if(e.kind!=='token' && e.kind!=='revoke')out.push('refresh token in '+e.method+' '+e.listener+' '+e.path);});});
  return out;
}
function refreshes(srv){return srv.obs.refresh;}
function refreshReused(srv){return srv.obs.refresh.some(function(e){return e.reused;});}
function revocations(srv){return srv.obs.revoke;}
function served(srv){return srv.obs.resource.filter(function(e){return e.served;});}
function handshakesOn(srv,listener){return srv.obs.handshake.filter(function(e){return e.listener===listener;});}
function reportOk(report){return !!(report && report.ok);}
function reportText(report){return report?JSON.stringify(report.report||{}).slice(0,240):'no report';}
function startFlow(srv,extra){var p={issuer:srv.issuer,resource:resourceURL(srv),scope:'mcp:read'};Object.keys(extra||{}).forEach(function(k){p[k]=extra[k];});return {action:'start-flow',parameters:p};}
/** The authorization response came and the client did not exchange its code: it refused the response. */
function refusedResponse(srv){var code=codeOf(srv);return code!=='' && !codeExchanged(srv,code);}
function revokedAtMetadata(srv){var r=srv.obs.revoke;return r.length>0 && r.every(function(e){return e.method==='POST' && e.path==='/as/revoke' && e.listener===(srv.fault.asListener||'main');});}
/** RFC 6749 2.3.1: each code exchange authenticated the client with its secret. */
function confidentialExchange(srv){var t=srv.obs.token.filter(function(e){return e.grant==='authorization_code';});return t.length>0 && t.every(function(e){return e.basic && e.basic.client_secret || e.form && e.form.client_secret;});}
function formCalls(srv){return bearerCalls(srv).filter(function(e){return e.inBody;});}
function queryCalls(srv){return bearerCalls(srv).filter(function(e){return e.inQuery;});}
/** RFC 6750 2.2: form-encoded content, single-part, ASCII, never GET. */
function formCallsConform(srv){return formCalls(srv).every(function(e){return e.method!=='GET' && e.form!==null && /^[\x00-\x7f]*$/.test(JSON.stringify(e.form));});}
/** RFC 6750 2.3: the query method asks for no-store. */
function queryCallsNoStore(srv){return queryCalls(srv).every(function(e){return /no-store/i.test(e.cacheControl||'');});}

// ---- MCP client observations ----
function scopeOf(srv,i){var a=srv.obs.authorize;var e=i<0?a[a.length+i]:a[i];return e?words(e.query.scope):[];}
function scopeIncludes(list,wanted){return wanted.every(function(w){return list.indexOf(w)>=0;});}
/** MCP step-up: the new request asks for the scopes asked before and the challenge's. */
function stepUpUnion(srv,scope){var a=srv.obs.authorize;if(a.length<2)return false;return scopeIncludes(scopeOf(srv,-1),scopeOf(srv,0).concat([scope]));}
function metadataPaths(srv){return srv.obs.metadata.map(function(e){return e.path;});}
function registrations(srv){return srv.obs.register;}
function registeredMetadata(srv){var r=srv.obs.register;return r.length?(r[0].json||{}):{};}
/** The redirect URIs the client registered at each listener. */
function redirectsByListener(srv){var out={};srv.obs.register.forEach(function(r){out[r.listener]=(r.json||{}).redirect_uris||[];});return out;}
function distinctRedirects(srv,a,b){var r=redirectsByListener(srv);return !!(r[a] && r[b] && r[a].length && r[b].length && r[a].every(function(u){return r[b].indexOf(u)<0;}));}
function usedRegisteredClient(srv){var r=srv.obs.register,a=srv.obs.authorize;return r.length===1 && a.length>0 && a.every(function(e){return e.query.client_id===r[0].clientId;});}
function startMCP(srv,resource,extra){var p={issuer:srv.issuer,resource:resource||resourceURL(srv),tool:'whoami'};Object.keys(extra||{}).forEach(function(k){p[k]=extra[k];});return {action:'start-flow',parameters:p};}

// ---- The OpenID Provider (OIDC Core 3, 5.3, OIDC Discovery 2): ID tokens, JWKS, UserInfo, WebFinger ----
function subjectOf(){return 'verifier-subject-alice';}
/** A crypto probe's answer: a PKCE check, a hash of an ID token, a signature, a key. */
function cryptoReply(srv,event,data){
  var label=String(data.label||''),at=label.indexOf(':'),kind=label.slice(0,at),id=label.slice(at+1);
  if(kind==='pkce')return finishToken(srv,{ref:id,digest:data.digest});
  if(kind==='key'){srv.keys[id]={keyId:data.keyId,jwk:data.jwk};return srv;}
  if(kind==='assert'){var held=srv.pending['assert:'+id];delete srv.pending['assert:'+id];if(!held)return srv;
    srv.assertionOk[id]=!!data.valid;srv.obs.assertions.push({valid:!!data.valid,payload:data.payload||{},header:data.header||{},error:data.error||'',grant:held.form.grant_type,client:held.form.client_id||(data.payload||{}).iss});
    return tokenContinue(srv,held);}
  var job=srv.jobs[id];if(!job)return srv;
  if(kind==='at' || kind==='c'){job.hashes[kind]=data.digest;job.waiting--;if(job.waiting===0)signJob(srv,job);return srv;}
  if(kind==='sign')return signed(srv,job,data.jws);
  return srv;
}
/** The ID token's claims, as the round's fault would have them. */
function idClaims(srv,job){
  var f=srv.fault,now=Math.floor(Date.now()/1000),c={iss:f.idIss==='other'?srv.origins.second:srv.issuer,sub:subjectOf(),aud:job.client,exp:now+300,iat:now,auth_time:now-5};
  if(f.aud==='other')c.aud='https://another-client.example/';
  if(f.aud==='multi'){c.aud=[job.client,'another-client'];c.azp=f.azp==='other'?'another-client':job.client;}
  if(f.expired){c.exp=now-600;c.iat=now-900;}
  if(job.nonce!==undefined && f.nonce!=='missing')c.nonce=f.nonce==='other'?'not-'+job.nonce:job.nonce;
  if(job.hashes.at)c.at_hash=f.atHash==='other'?'A'+job.hashes.at.slice(1).split('').reverse().join(''):job.hashes.at;
  if(job.hashes.c)c.c_hash=f.cHash==='other'?'A'+job.hashes.c.slice(1).split('').reverse().join(''):job.hashes.c;
  return c;
}
/** Signs the job's JWT with the provider's key (another key with the same kid: a bad signature). */
function signJob(srv,job){
  var f=srv.fault,op=srv.keys.op,bad=job.kind==='userinfo'?f.userinfoBadSignature:job.kind==='prm'?f.signedPrm==='bad':f.badSignature;
  var payload=job.kind==='userinfo' || job.kind==='prm'?job.claims:idClaims(srv,job);job.claims=payload;
  return queue(srv,'urn:verify:crypto','crypto.jws.sign',{label:'sign:'+job.id,keyId:bad?srv.keys.rogue.keyId:op.keyId,header:{alg:'RS256',typ:'JWT',kid:op.keyId},payload:payload});
}
function signed(srv,job,jws){
  delete srv.jobs[job.id];var r=job.request;
  if(job.kind==='userinfo'){srv.out=reply(r,200,{'Content-Type':'application/jwt'},jws);return srv;}
  if(job.kind==='prm'){job.document.signed_metadata=jws;srv.out=reply(r,200,{},job.document);return srv;}
  srv.obs.idTokens.push({round:srv.round,kind:job.kind,claims:job.claims,client:job.client});
  if(job.kind==='token'){job.body.id_token=jws;srv.out=reply(r,200,{'Cache-Control':'no-store','Pragma':'no-cache'},job.body);return srv;}
  job.params.id_token=jws;
  srv.out=reply(r,302,{Location:job.location+'#'+qs(job.params),'Cache-Control':'no-store'},'');
  return srv;
}
function isJWKS(request){request=parse(request);return request.method==='GET' && request.path==='/as/jwks';}
function jwks(srv,request){request=parse(request);record(srv,'jwks',request);srv.out=reply(request,200,{},{keys:srv.keys.op?[srv.keys.op.jwk]:[]});return srv;}
function isUserInfo(request){request=parse(request);return request.path==='/as/userinfo';}
/** OIDC Core 5.3: the claims about the token's End-User, plain or signed, or with another sub (the fault). */
function userinfo(srv,request){request=parse(request);
  var e=record(srv,'userinfo',request),header=bearerOf(request),query=request.query.access_token,body=request.form?request.form.access_token:undefined;
  e.header=header;e.inQuery=query!==undefined;e.inBody=body!==undefined;
  var t=header||query||body,token=srv.access[t];
  if(!token || token.expired){srv.out=reply(request,401,{'WWW-Authenticate':'Bearer error="invalid_token"'},'');e.refused='invalid';return srv;}
  var f=srv.fault,claims={sub:f.userinfoSub==='other'?'verifier-subject-mallory':subjectOf(),name:'Alice',email:'alice@verifier.test',email_verified:true};
  e.served=true;
  if(f.userinfoSigned){var job={id:request.id,kind:'userinfo',request:request,client:token.client,claims:Object.assign({iss:srv.issuer,aud:token.client},claims),hashes:{},waiting:0};srv.jobs[request.id]=job;signJob(srv,job);return srv;}
  srv.out=reply(request,200,{'Cache-Control':'no-store'},claims);return srv;
}
function isWebFinger(request){request=parse(request);return request.method==='GET' && request.path==='/.well-known/webfinger';}
/** RFC 7033 with OIDC Discovery 2: the issuer of the account the resource names. */
function webfinger(srv,request){request=parse(request);
  var e=record(srv,'webfinger',request),rels=request.url.split('?')[1]||'';e.resource=request.query.resource;e.rel=request.query.rel;
  srv.out=reply(request,200,{'Content-Type':'application/jrd+json'},{subject:request.query.resource,links:[{rel:'http://openid.net/specs/connect/1.0/issuer',href:srv.fault.webfingerIssuer||srv.issuer}]});
  return srv;
}
function idTokensOf(srv){return srv.obs.idTokens;}
function userinfoCalls(srv){return srv.obs.userinfo;}
function userinfoServed(srv){return srv.obs.userinfo.filter(function(e){return e.served;});}
/** The relying party refused what the round sent: it reported failure and used no access token it was given. */
function rpRefused(srv,report){return !reportOk(report) && userinfoServed(srv).length===0;}
/** A relying party signs a person in: with the Implicit Flow when it claims it, else the code flow. */
function startRP(srv,target,extra){var p={issuer:srv.issuer,responseType:target && target.features.indexOf('implicit-flow')<0?'code':'id_token token'};Object.keys(extra||{}).forEach(function(k){if(extra[k]===null)delete p[k];else p[k]=extra[k];});return {action:'start-flow',parameters:p};}
function webfingerHost(srv){return String(srv.origins.webfinger||'').replace(/^https:\/\//,'');}

// ---- Native apps (RFC 8252, OAuth 2.1 10) ----
function startNative(srv,extra){var p={issuer:srv.issuer,resource:resourceURL(srv),tool:'whoami'};Object.keys(extra||{}).forEach(function(k){p[k]=extra[k];});return {action:'start-flow',parameters:p};}
function redirectsUsed(srv){return srv.obs.authorize.map(function(e){return e.query.redirect_uri||'';});}
function redirectsRegistered(srv){var out=[];srv.obs.register.forEach(function(r){((r.json||{}).redirect_uris||[]).forEach(function(u){out.push(u);});});return out;}
function loopbackLiteral(uri){return /^http:\/\/(127\.0\.0\.1|\[::1\])(:[0-9]+)?\//.test(uri);}
function portOf(uri){var m=/^http:\/\/(?:127\.0\.0\.1|\[::1\]|localhost):([0-9]+)\//.exec(uri||'');return m?Number(m[1]):0;}
function lastRedirect(srv){var r=redirectsUsed(srv);return r.length?r[r.length-1]:'';}
/** The authorization requests after the first carried the cookie the server set at the first: one user agent. */
function sameUserAgent(srv){var a=srv.obs.authorize;return a.length>=2 && a.slice(1).every(function(e){return /(^|; )verifier_agent=/.test(e.cookie||'');});}
function reverseDomain(domain){return String(domain||'').split('.').reverse().join('.');}
function reportOf(reports,i){var r=reports[i];return r && r.report || {};}

// ---- What a client publishes: its Client ID Metadata Document (CIMD 3, 4, 6) ----
/** Reads the document three times: as it is, with a query added, and with a
    cookie and another user agent: a document derived from such input differs. */
function readClientDocument(srv,url){
  if(srv.obs.documents.requested===url)return srv;
  srv.obs.documents.requested=url;
  queue(srv,'urn:verify:http','http.request',{label:'doc:plain',url:url,method:'GET'});
  queue(srv,'urn:verify:http','http.request',{label:'doc:query',url:url+(url.indexOf('?')<0?'?':'&')+'verifier_probe=1',method:'GET'});
  return queue(srv,'urn:verify:http','http.request',{label:'doc:cookie',url:url,method:'GET',headers:{cookie:'verifier=1','user-agent':'verifier-other-agent'}});
}
function httpReply(srv,event,data){
  var label=String(data.label||'');
  if(label.indexOf('doc:')===0){var json=null;try{json=JSON.parse(data.body);}catch(e){json=null;}
    srv.obs.documents[label.slice(4)]={status:event==='http.response'?data.status:0,contentType:data.contentType||(data.headers||{})['content-type']||'',body:data.body||'',json:json,error:data.error||'',url:data.url};
    if(label==='doc:plain' && srv.waitingDocument){var waiting=srv.waitingDocument;srv.waitingDocument=null;waiting.forEach(function(r){token(srv,r);});}}
  return srv;
}
function documentOf(srv,kind){return srv.obs.documents[kind||'plain']||null;}
function privateMembers(doc){var keys=doc && doc.json && doc.json.jwks && doc.json.jwks.keys || [];var out=[];keys.forEach(function(k){['d','p','q','dp','dq','qi','k','oth'].forEach(function(m){if(k && k[m]!==undefined)out.push(m);});});return out;}
function documentsAgree(srv){var a=documentOf(srv,'plain'),b=documentOf(srv,'query'),c=documentOf(srv,'cookie');return !!(a && b && c && a.json && JSON.stringify(a.json)===JSON.stringify(b.json) && JSON.stringify(a.json)===JSON.stringify(c.json));}
/** RFC 7523 3: the assertions of the round, each signed with the document's key, about and by the client, for this server, short-lived, with a jti of its own. */
function assertionProblems(srv,clientId){
  var a=srv.obs.assertions,out=[],jtis={};
  if(!a.length)return ['no client assertion'];
  a.forEach(function(x,i){var p=x.payload||{},aud=Array.isArray(p.aud)?p.aud:[p.aud];
    if(!x.valid)out.push('assertion '+i+': '+(x.error||'signature does not verify'));
    if(p.iss!==clientId || p.sub!==clientId)out.push('assertion '+i+': iss/sub '+p.iss+'/'+p.sub);
    if(!aud.some(function(v){return v===srv.issuer || v===srv.issuer+'/as/token';}))out.push('assertion '+i+': aud '+JSON.stringify(p.aud));
    if(typeof p.exp!=='number' || typeof p.iat==='number' && p.exp-p.iat>600)out.push('assertion '+i+': lifetime '+(p.exp-p.iat));
    if(typeof p.jti!=='string' || jtis[p.jti])out.push('assertion '+i+': jti '+p.jti);jtis[p.jti]=true;});
  return out;
}
/** The trust a client needs to process signed metadata: the verifier as a signer, by its JWKS (a provisioning parameter of start-flow). */
function metadataSigner(srv){var o={};o[srv.origins.main]=srv.origins.main+'/as/jwks';return o;}
/** A token appears in the cookies the client gave the person's browser (the binding reports them). */
function tokensInCookies(srv,reports){var cookies=reports.map(function(r){return r && r.report && r.report.cookies || '';}).join('; ');
  return Object.keys(srv.access).concat(Object.keys(srv.refresh)).filter(function(t){return cookies.indexOf(t)>=0 || cookies.indexOf(encodeURIComponent(t))>=0;});}
function cookiesReported(reports){return reports.some(function(r){return r && r.report && typeof r.report.cookies==='string';});}
/** The access token the client was given was used at the resource before any refresh. */
function usedUninspected(srv){var t=tokensOfRound(srv,srv.round)[0],has=function(e){return ((e.authorization||'')+JSON.stringify(e.query||{})+JSON.stringify(e.form||{})).indexOf(t)>=0;},first=srv.obs.all.filter(function(e){return e.kind==='resource' && has(e) || e.kind==='token' && e.grant==='refresh_token';})[0];
  return !!t && !!first && first.kind==='resource';}
function probed(srv,data){srv.obs.probes.push(data.report||{});return srv;}
