// The lab's world: providers, sites, a login page and browsers on one simulated
// network and one simulated clock. A provider is this project's charts behind
// its gateway (gateway.mjs), with the lab's processors; it may log its users in
// at an upstream provider, which is another provider of the same world. Every
// request and response crosses world.fetch, which records it for the message
// sequence the lab draws. Nothing here touches a real network, clock or disk.
import {createGateway} from '../gateway.mjs';
import {authorizationProfile,compatibilityProfiles} from '../protocol/profiles.mjs';
import {LabProcessors} from './processors.mjs';
import {ActorHost} from './actor-host.mjs';
import {hash} from './crypto.mjs';

export const LAB_START=1795680000;
const LOGIN='https://login.lab';
const text=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');

export class World {
  /** {tinyactors, image, datamodel} */
  constructor({tinyactors,image,datamodel='native',passwords=false}) {
    this.tinyactors=tinyactors;this.image=image;this.datamodel=datamodel;this.passwords=passwords;
    this.time=LAB_START;this.parties=new Map();this.providers=new Map();this.browsers=new Map();
    this.events=[];this.listeners=new Set();this.sequence=0;this.logins=new Map();this.loginCounter=0;
    this.users=[{subject:'alice',name:'Alice',password:'correct horse'},{subject:'bob',name:'Bob',password:'battery staple'}];
    // The network's trust: every https party holds a certificate for its host from
    // the lab's root; DNS resolves names to addresses, some of them internal.
    this.certificates=new Map();this.trustedRoots=new Set(['Lab Root CA']);this.addresses=new Map();this.tampers=new Map();this.failedLogins=new Map();
    this.site(LOGIN,request=>this.loginSite(request));
  }
  now(){return this.time}
  /** Moves the simulated clock of the world and of every provider. */
  async advance(seconds){this.time+=seconds;this.trace({kind:'clock',seconds});for(const provider of this.providers.values())await provider.host.advance(seconds);for(const client of (this.clients||new Map()).values())await client.host.advance(seconds);for(const host of this.clientHosts||[])await host.advance(seconds)}
  trace(entry){const event={seq:++this.sequence,at:this.time,...entry};this.events.push(event);for(const listener of this.listeners)listener(event);return event}
  subscribe(listener){this.listeners.add(listener);return()=>this.listeners.delete(listener)}

  /** A site: handle(request) -> {status, headers, body}. */
  site(origin,handle){this.parties.set(origin,{kind:'site',origin,handle});this.certify(origin)}
  /** A certificate for origin's host from the lab's root (the default for every https party). */
  certify(origin,certificate={}){const url=new URL(origin);if(url.protocol==='https:')this.certificates.set(url.origin,{subject:url.hostname,issuer:'Lab Root CA',revoked:false,...certificate})}
  /** A client certificate for a party (mutual TLS, RFC 8705), from the lab's root
      unless another issuer is named: its subject DN (RFC 4514), its DNS names and
      its SHA-256 thumbprint (x5t#S256). The party presents it with
      fetch(..., {certificate: true}). */
  async clientCertificate(origin,{subject='CN='+new URL(origin).hostname,dnsNames=[new URL(origin).hostname],issuer='Lab Root CA'}={}) {
    this.clientCertificates??=new Map();
    const certificate={subject,dnsNames:dnsNames.map(name=>name.toLowerCase()),issuer,revoked:false,thumbprint:await hash('lab client certificate\n'+origin+'\n'+subject+'\n'+issuer+'\n'+(this.clientCertificates.size+1))};
    this.clientCertificates.set(origin,certificate);this.trace({kind:'certificate',party:origin,subject,issuer});return certificate;
  }
  /** What a TLS server learns of the client certificate a party presented: null without one. */
  presentedCertificate(certificate){return certificate?{thumbprint:certificate.thumbprint,subject:certificate.subject,dnsNames:[...certificate.dnsNames],trusted:this.trustedRoots.has(certificate.issuer)&&!certificate.revoked}:null}
  /** DNS hijacking: requests for origin reach the attacker's handler, which holds
      no certificate for the host from a trusted root. Returns a function that undoes it. */
  hijack(origin,handle,certificate={subject:'attacker.lab',issuer:'Attacker CA'}){
    const party=this.parties.get(origin),cert=this.certificates.get(origin);
    this.parties.set(origin,{kind:'site',origin,handle,hijacked:true});this.certificates.set(origin,{revoked:false,...certificate});this.trace({kind:'hijack',origin});
    return()=>{if(party)this.parties.set(origin,party);else this.parties.delete(origin);if(cert)this.certificates.set(origin,cert);else this.certificates.delete(origin)};
  }
  /** The lab root's certificate revocation list (RFC 5280): origin's certificate is listed. */
  revoke(origin){const cert=this.certificates.get(origin);if(cert)cert.revoked=true}
  /** Why a TLS client must refuse origin's certificate, or null. */
  certificateProblem(target){
    if(target.protocol!=='https:')return 'not https';
    const cert=this.certificates.get(target.origin);
    if(!cert)return 'no certificate';
    if(!this.trustedRoots.has(cert.issuer))return 'certificate from an untrusted issuer ('+cert.issuer+')';
    if(cert.subject!==target.hostname)return 'certificate for '+cert.subject+', not '+target.hostname;
    if(cert.revoked)return 'certificate revoked (on the certificate revocation list)';
    return null;
  }
  /** DNS: the address a host name resolves to; an IP literal is itself. */
  dns(host,address){this.addresses.set(host,address)}
  resolve(host){host=host.replace(/^\[|\]$/g,'');if(/^[0-9.]+$/.test(host)||host.includes(':'))return host;if(host==='localhost')return '127.0.0.1';return this.addresses.get(host)||'203.0.113.'+(1+[...host].reduce((a,c)=>(a*31+c.charCodeAt(0))%250,0))}
  /** Internal addresses (RFC 1918, loopback, link-local, unique local) that an SSRF guard refuses. */
  isInternal(address){return /^(10\.|127\.|169\.254\.|192\.168\.|172\.(1[6-9]|2[0-9]|3[01])\.|0\.)/.test(address)||address==='::1'||/^f[cd]/i.test(address)||/^fe80:/i.test(address)}
  /** A party that changes what crosses the network to or from origin:
      {request(request) -> request, response(request, response) -> response}. */
  tamper(origin,changes){this.tampers.set(origin,changes);return()=>this.tampers.delete(origin)}

  /** A provider at origin, with a profile of authorization-profiles.xml. With an
      upstream provider's origin, it logs its users in there as a client. */
  // deployment: further settings of the provider's configuration (the attesters it
  // trusts, whether it requires DPoP nonces or attestation challenges).
  async provider(origin,{profile='oauth21',upstream=null,ownSignIn=false,mcpRedirectPolicy=true,compatibility=[],introspectionClientIds=[],resource=origin+'/mcp',issuer=origin,deployment={}}={}) {
    const features=authorizationProfile(profile);
    const settings={upstream:upstream?{issuer:upstream,authorization:upstream+'/authorize',token:upstream+'/token',jwks:upstream+'/jwks',clientId:null,credential:null}:null};
    const cfg=()=>({profile,features,issuer,resource,resourceMetadata:origin+'/.well-known/oauth-protected-resource/mcp',scopes:features.scopes.join(' '),mcpVersion:'2025-11-25',now:this.time,
      compatibilityProfiles:compatibility.length?compatibility:compatibilityProfiles(),mcpRedirectPolicy,introspectionClientIds,
      authenticationProcessor:settings.upstream?'google':'urn:corpo:authentication',authenticationIssuer:origin,authenticationCallback:origin+'/login/authentication/callback',
      googleIssuer:settings.upstream?.issuer||'https://accounts.google.com',googleClientId:settings.upstream?.clientId||'unregistered',
      googleAuthorization:settings.upstream?.authorization||'https://accounts.google.com/o/oauth2/v2/auth',googleToken:settings.upstream?.token||'https://oauth2.googleapis.com/token',googleCallback:origin+'/login/google/callback',...deployment});
    const processors=await LabProcessors.create({world:this,name:origin,hooks:{},upstream:settings.upstream});
    const gateway=createGateway({origin:()=>origin,cfg,random:()=>processors.random(),digest:value=>String(value).length.toString(16),
      privateAddress:()=>false,allowedHosts:()=>[],inspectorKeyMatches:null,fixtureGoogle:false,
      registrationRequestsPerMinute:10000,registrationConcurrentLimit:10000,actorRuntime:'tinyactors',authorizationProfile:profile,log:message=>this.trace({kind:'log',party:origin,message}),
      clientCertificate:req=>this.presentedCertificate(req.socket?.clientCertificate)});
    processors.hooks=gateway.hooks;
    const host=new ActorHost({tinyactors:this.tinyactors,image:this.image,processors,system:new URL(origin).hostname.replaceAll('.','-'),datamodel:this.datamodel,
      observe:event=>this.trace({...event,party:origin})});
    gateway.attach({host,adapters:processors});
    const provider={kind:'provider',origin,profile,gateway,host,processors,cfg,settings,ownSignIn};
    this.parties.set(origin,provider);this.providers.set(origin,provider);this.certify(origin);
    await host.spawn('maintenance',{cfg:cfg()});await host.settle({timeoutMs:15000});
    if(settings.upstream){
      // This provider registers at its upstream as a confidential client, through the upstream's registration endpoint.
      const registered=await this.fetch(upstream+'/register',{method:'POST',from:origin,json:{client_name:origin,redirect_uris:[origin+'/login/google/callback'],token_endpoint_auth_method:'client_secret_basic',grant_types:['authorization_code'],scope:'openid'}});
      if(registered.status!==201)throw Error(origin+' could not register at '+upstream+': '+JSON.stringify(registered.body));
      settings.upstream.clientId=registered.body.client_id;settings.upstream.credential={client_id:registered.body.client_id,client_secret:registered.body.client_secret};
    }
    return provider;
  }

  /** A web application at origin that signs people in at an authorization server
      (its issuer) and calls a protected resource for them: the oauth-client chart,
      one actor per browser session. It registers itself through the issuer's
      registration endpoint, as a public client or a confidential one. */
  //  With issuers (several authorization servers) it registers at each with a
  //  redirect URI of its own (/callback/<host>), and servers adds ones it was
  //  registered at by hand; the person picks one with /login?issuer=.
  //  architecture ('bff', 'token-mediating'), issParameter ('require',
  //  'unsupported'), authorizationHeader (false: the token cannot go in the
  //  header) and queryAllowed are the chart's options.
  async client(origin,{issuer,issuers=null,servers=null,resource=issuer+'/mcp',scope='mcp:read',confidential=false,name=origin,architecture=null,issParameter=null,authorizationHeader=true,queryAllowed=false,requestObject=false}={}) {
    // A request_uri of 256 random bits, registered with the client (OIDC Core 6.2).
    const requestObjectUri=requestObject?origin+'/request/'+[...globalThis.crypto.getRandomValues(new Uint8Array(32))].map(b=>b.toString(16).padStart(2,'0')).join(''):null;
    const several=!!(issuers&&issuers.length>1||servers);
    const register=async at=>{
      const redirectUri=several?origin+'/callback/'+new URL(at).host:origin+'/callback';
      const registered=await this.fetch(at+'/register',{method:'POST',from:origin,json:{client_name:name,redirect_uris:[redirectUri],token_endpoint_auth_method:confidential?'client_secret_basic':'none',grant_types:['authorization_code','refresh_token'],application_type:'web',scope,...(requestObjectUri?{request_uris:[requestObjectUri]}:{})}});
      if(registered.status!==201)throw Error(origin+' could not register at '+at+': '+JSON.stringify(registered.body));
      return{issuer:at,clientId:registered.body.client_id,clientSecret:registered.body.client_secret||null,redirectUri};
    };
    const own={};for(const at of issuers||[issuer])own[at]=await register(at);
    const first=own[(issuers||[issuer])[0]];
    const cfg={issuer:first.issuer,clientId:first.clientId,clientSecret:first.clientSecret,redirectUri:first.redirectUri,resource,scope,...(several?{servers:{...own,...(servers||{})}}:{}),...(architecture?{architecture}:{}),...(issParameter?{issParameter}:{}),...(authorizationHeader===false?{authorizationHeader:false}:{}),...(queryAllowed?{queryAllowed:true}:{}),...(requestObjectUri?{requestObjectUri}:{})};
    const client={};
    const pending=new Map(),sessions=new Map();let counter=0;
    const processors=await LabProcessors.create({world:this,name:origin,hooks:{onResponse:response=>{const done=pending.get(response.requestId);if(done){pending.delete(response.requestId);done(response)}}}});
    const host=new ActorHost({tinyactors:this.tinyactors,image:this.image,processors,system:new URL(origin).hostname.replaceAll('.','-'),datamodel:this.datamodel,observe:event=>this.trace({...event,party:origin})});
    const answer=async(actor,event,data)=>{const requestId=origin+'#'+(++counter);const reply=new Promise(resolve=>pending.set(requestId,resolve));await host.send(actor,event,{...data,requestId});await host.idle();return Promise.race([reply,new Promise(resolve=>setTimeout(()=>resolve({status:504,headers:{},body:{error:'no_answer'}}),5000))])};
    const page=(response,cookie)=>({status:response.status,headers:{...response.headers,...(cookie?{'Set-Cookie':cookie}:{}),...(typeof response.body==='object'?{'Content-Type':'application/json'}:{})},body:typeof response.body==='object'?JSON.stringify(response.body):response.body});
    this.site(origin,async request=>{
      if(requestObjectUri&&request.url.href.split('?')[0]===requestObjectUri)return client.requestObjectOwner===undefined?{status:404,headers:{},body:''}:page(await answer(client.requestObjectOwner,'request-object',{from:request.from}));
      const session=/(?:^|; )session=([^;]+)/.exec(request.headers.cookie||'')?.[1],actor=sessions.get(session);
      if(request.url.pathname==='/login'){
        const id=processors.random(),spawned=await host.spawn('oauth-client',{cfg});sessions.set(id,spawned);client.requestObjectOwner=spawned;
        const issuer=request.url.searchParams.get('issuer');
        return page(await answer(spawned,'login',issuer?{issuer}:{}),'session='+id+'; HttpOnly; Secure; SameSite=Lax; Path=/');
      }
      if(actor===undefined)return{status:401,headers:{'Content-Type':'text/plain'},body:'Not signed in'};
      if(request.url.pathname==='/callback'||request.url.pathname.startsWith('/callback/'))return page(await answer(actor,'callback',{params:Object.fromEntries(request.url.searchParams),url:request.url.href}));
      if(request.url.pathname==='/call')return page(await answer(actor,'call',{method:request.url.searchParams.get('method')||'tools/call',params:{name:request.url.searchParams.get('tool')||'whoami'},http:request.url.searchParams.get('http')||'POST'}));
      if(request.url.pathname==='/token')return page(await answer(actor,'access-token',{}));
      if(request.url.pathname==='/logout')return page(await answer(actor,'logout',{}));
      return{status:404,headers:{},body:'Not found'};
    });
    Object.assign(client,{kind:'client',origin,cfg,host,processors,sessions});this.clients??=new Map();this.clients.set(origin,client);return client;
  }

  /** A browser of the person named, with its own cookies. */
  browser(name){const browser=new Browser(this,name);this.browsers.set(name,browser);return browser}
  /** Another tab of a person's browser: its own page, the same cookies. */
  tab(person){const first=this.browsers.get(person);if(!first)throw Error('No person '+person);let n=2;while(this.browsers.has(person+' (tab '+n+')'))n++;const tab=new Browser(this,person+' (tab '+n+')',first.jar);this.browsers.set(tab.name,tab);return tab}

  /** The network: a request to an origin of the world; JSON bodies parsed. */
  // With verify, the caller is a TLS client that checks the certificate chain
  // before it sends anything: a request to a host whose certificate it must
  // refuse throws, and the party never sees the request.
  // With certificate, the caller presents its client certificate (clientCertificate).
  async fetch(url,{method='GET',headers={},form=null,json=null,from='?',cookie=null,verify=false,certificate=false}={}) {
    let target=new URL(url);const party=this.parties.get(target.origin);
    if(verify){const problem=this.certificateProblem(target);if(problem){this.trace({kind:'tls-refused',from,to:target.origin,reason:problem});throw Object.assign(Error('TLS: '+problem),{tls:problem})}}
    const body=form?new URLSearchParams(Object.entries(form).filter(([,v])=>v!==undefined&&v!==null)).toString():json!==null?JSON.stringify(json):'';
    const presented=certificate?this.clientCertificates?.get(from)||null:null;
    if(certificate&&!presented)throw Error(from+' holds no client certificate');
    let request={...(presented?{clientCertificate:presented}:{}),method,url:target.href,headers:{host:target.host,...(form?{'content-type':'application/x-www-form-urlencoded'}:json!==null?{'content-type':'application/json'}:{}),...(cookie?{cookie}:{}),...lowercase(headers)},body,from};
    const sent=this.trace({kind:'request',from,to:target.origin,method,path:target.pathname+target.search,headers:request.headers,body:form||json||undefined});
    const tamper=this.tampers.get(target.origin);
    if(tamper?.request){request=await tamper.request(request);target=new URL(request.url)}
    let response;
    if(!party)response={status:502,headers:{},body:'No such host in the lab: '+target.origin};
    else if(party.kind==='site')response=await party.handle({...request,url:target});
    else if(party.ownSignIn&&['/sign-in','/signed-in'].includes(target.pathname))response=this.loginSite({...request,url:target});
    else response=await serve(party,request,target);
    if(tamper?.response)response=await tamper.response(request,response);
    const parsed={...response,body:typeof response.body==='string'&&/json/.test(response.headers?.['content-type']||response.headers?.['Content-Type']||'')?safeJSON(response.body):response.body};
    this.trace({kind:'response',from:target.origin,to:from,status:parsed.status,location:parsed.headers?.Location||parsed.headers?.location,reply:sent.seq,body:typeof parsed.body==='object'?parsed.body:undefined});
    return parsed;
  }

  // The login page of providers that authenticate their users themselves.
  // A provider made with ownSignIn serves the page at its own origin
  // (origin/sign-in): a scenario's cast then reads as the parties a person
  // knows. Otherwise every provider shares the world's login site.
  signInOrigin(provider){return this.providers.get(provider)?.ownSignIn?provider:LOGIN}
  loginPage(provider,state){return this.signInOrigin(provider)+'/sign-in?'+new URLSearchParams({provider,state})}
  redeemLogin(provider,code,state){const login=this.logins.get(code);if(!login||login.provider!==provider||login.state!==state)return null;this.logins.delete(code);return login.identity}
  loginSite(request) {
    const provider=request.url.searchParams.get('provider'),state=request.url.searchParams.get('state');
    // With passwords, the page asks for one, and the login service protects the
    // people's credentials from guessing: after five wrong passwords an account
    // is locked for fifteen minutes, whatever password comes next.
    if(request.url.pathname==='/sign-in')return{status:200,headers:{'Content-Type':'text/html'},body:'<!doctype html><title>Sign in</title><h1>Sign in to '+text(provider)+'</h1>'+this.users.map(user=>'<form method="'+(this.passwords?'post':'get')+'" action="'+this.signInOrigin(provider)+'/signed-in"><input type="hidden" name="provider" value="'+text(provider)+'"><input type="hidden" name="state" value="'+text(state)+'"><input type="hidden" name="user" value="'+text(user.subject)+'">'+(this.passwords?'<input type="password" name="password" value="">':'')+'<button>'+text(user.name)+'</button></form>').join('')};
    if(request.url.pathname==='/signed-in'){
      const fields=request.method==='POST'?new URLSearchParams(request.body):request.url.searchParams;
      const user=this.users.find(u=>u.subject===fields.get('user')),target=this.providers.get(provider||fields.get('provider'));
      if(!user||!target)return{status:400,headers:{},body:'Unknown user or provider'};
      if(this.passwords){
        const record=this.failedLogins.get(user.subject)||{count:0,lockedUntil:0};
        if(record.lockedUntil>this.time){this.trace({kind:'login-locked',user:user.subject});return{status:429,headers:{'Content-Type':'text/plain','Retry-After':String(record.lockedUntil-this.time)},body:'Account temporarily locked after repeated failed sign-ins'}}
        if(fields.get('password')!==user.password){record.count++;if(record.count>=5){record.lockedUntil=this.time+900;record.count=0}this.failedLogins.set(user.subject,record);return{status:401,headers:{'Content-Type':'text/plain'},body:'Wrong password'}}
        this.failedLogins.delete(user.subject);
      }
      const state=fields.get('state');
      const code='login-'+(++this.loginCounter);this.logins.set(code,{provider:target.origin,state,identity:{subject:user.subject,auth_time:this.time,...(user.profile?{profile:structuredClone(user.profile)}:{})}});
      return{status:302,headers:{Location:target.cfg().authenticationCallback+'?'+new URLSearchParams({code,state})},body:''};
    }
    return{status:404,headers:{},body:'Not found'};
  }
  async close(){for(const provider of this.providers.values()){await provider.gateway.close();await provider.host.close()}for(const client of (this.clients||new Map()).values())await client.host.close();for(const host of this.clientHosts||[])await host.close()}
}

function lowercase(headers){return Object.fromEntries(Object.entries(headers).map(([k,v])=>[k.toLowerCase(),v]))}
function safeJSON(body){try{return JSON.parse(body)}catch{return body}}

// The gateway reads a request and writes a response through Node's objects; these
// stand-ins carry exactly what it uses.
function serve(provider,request,target) {
  return new Promise(resolve=>{
    const headers={},onFinish=[];let status=200,done=false;
    const res={req:{method:request.method,url:target.pathname+target.search},headersSent:false,destroyed:false,writableEnded:false,
      setHeader(name,value){headers[name]=value},getHeader(name){return headers[name]},
      writeHead(code,more={}){status=code;Object.assign(headers,more);this.headersSent=true;return this},
      end(body=''){if(done)return;done=true;this.writableEnded=true;for(const fn of onFinish)fn();resolve({status,headers,body:typeof body==='string'?body:new TextDecoder().decode(body)})},
      once(event,fn){if(event==='finish')onFinish.push(fn)},destroy(){this.destroyed=true}};
    const bytes=new TextEncoder().encode(request.body);
    const req={method:request.method,url:target.pathname+target.search,headers:request.headers,socket:{remoteAddress:request.from,clientCertificate:request.clientCertificate||null},
      async *[Symbol.asyncIterator](){if(bytes.length)yield bytes}};
    Promise.resolve(provider.gateway.handle(req,res)).catch(error=>resolve({status:500,headers:{},body:String(error)}));
  });
}

/** A person's browser: cookies per origin, redirects followed, forms submitted. */
export class Browser {
  constructor(world,name,jar=new Map(),device=null){this.world=world;this.name=name;this.jar=jar;this.history=[];this.page=null;this.device=device;this.storage=new Map()}
  cookies(origin){return[...(this.jar.get(origin)||new Map())].map(([k,v])=>k+'='+v).join('; ')}
  remember(origin,setCookie) {
    if(!setCookie)return;const jar=this.jar.get(origin)||new Map();this.jar.set(origin,jar);
    for(const cookie of [].concat(setCookie)){const [pair,...attributes]=cookie.split(';');const at=pair.indexOf('=');const name=pair.slice(0,at).trim(),value=pair.slice(at+1).trim();if(attributes.some(a=>/max-age=0/i.test(a)))jar.delete(name);else jar.set(name,value)}
  }
  /** Goes to url (GET, or a form's method), following redirects; returns the page it lands on. */
  async open(url,{method='GET',form=null}={}) {
    let current=new URL(url),hops=0;
    for(;;){
      // On a device, the operating system may hand a URL to an app instead of the
      // network: a private-use scheme, a claimed https link, a loopback port.
      const routed=this.device?await this.device.route(current,this):null;
      if(routed){this.page={url:current.href,...routed};this.history.push(current.href);return this.page}
      if(!/^https?:$/.test(current.protocol)){this.page={url:current.href,status:0,headers:{},body:'No application handles '+current.protocol};this.history.push(current.href);return this.page}
      const response=await this.world.fetch(current.href,{method,form,from:this.name,cookie:this.cookies(current.origin)||null});
      this.remember(current.origin,response.headers?.['Set-Cookie']||response.headers?.['set-cookie']);
      const location=response.headers?.Location||response.headers?.location;
      if([301,302,303,307].includes(response.status)&&location&&++hops<20){current=new URL(location,current);if(response.status!==307){method='GET';form=null}continue}
      this.page={url:current.href,...response};this.history.push(this.page.url);return this.page;
    }
  }
  /** The forms of the current page: {action, method, fields, label}. */
  forms() {
    const html=typeof this.page?.body==='string'?this.page.body:'';
    return [...html.matchAll(/<form\b([^>]*)>([\s\S]*?)<\/form>/g)].map(([,attributes,inner])=>({
      action:new URL(unescape(/action="([^"]*)"/.exec(attributes)?.[1]||this.page.url),this.page.url).href,
      method:(/method="([^"]*)"/.exec(attributes)?.[1]||'get').toUpperCase(),
      fields:Object.fromEntries([...inner.matchAll(/<input\b[^>]*name="([^"]*)"[^>]*value="([^"]*)"/g)].map(([,n,v])=>[unescape(n),unescape(v)])),
      buttons:[...inner.matchAll(/<button\b([^>]*)>([\s\S]*?)<\/button>/g)].map(([,a,label])=>({name:/name="([^"]*)"/.exec(a)?.[1],value:/value="([^"]*)"/.exec(a)?.[1],label:label.replace(/<[^>]+>/g,'').trim()}))}));
  }
  /** Submits the form whose button label matches (a string or a RegExp). */
  async submit(label,extra={}) {
    const forms=this.forms(),match=forms.find(f=>f.buttons.some(b=>label instanceof RegExp?label.test(b.label):b.label===label));
    if(!match)throw Error(this.name+' sees no button '+label+' on '+this.page?.url);
    const button=match.buttons.find(b=>label instanceof RegExp?label.test(b.label):b.label===label);
    const fields={...match.fields,...(button.name?{[button.name]:button.value}:{}),...extra};
    if(match.method==='GET'){const target=new URL(match.action);for(const [k,v] of Object.entries(fields))target.searchParams.set(k,v);return this.open(target.href)}
    return this.open(match.action,{method:'POST',form:fields});
  }
}
function unescape(value){return value.replaceAll('&quot;','"').replaceAll('&#39;',"'").replaceAll('&lt;','<').replaceAll('&gt;','>').replaceAll('&amp;','&')}
