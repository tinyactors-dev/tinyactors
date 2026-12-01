// The client-driver binding for this project's client charts
// (charts/oauth-client.scxml, charts/mcp-client.scxml), which run in the lab's
// world (lab/world.mjs). The verifier is a party of the real network: every
// request a lab party sends to a listener's origin leaves the simulated network
// through a bridge and crosses real HTTPS (networkFetch: the test CA, the host
// name checked), so the verifier sees exactly what the client sends.
//
// client-driver.command (verify/contracts/processors.xml), by action:
//   start-flow    {issuer, resource, scope?, tool?, preregistered?}: a new
//                 session of a newly configured client: it registers (the
//                 oauth client at the issuer's /register; the MCP agent as it
//                 discovers), then a person's browser signs in (oauth) or calls
//                 a tool (MCP)
//   call-resource {tool?, resource?}: the same session calls the resource again
//   log-out       {}: the session signs out
//   refresh       not offered: these clients refresh when a call is refused
// Each is answered with client-driver.reported {action, ok, report: {status,
// url, body, error?}}: what the client showed the person at the end of the
// navigation.
//
// A mutant is a small proxy around the real client (mutants below): it changes
// what crosses the bridge or what the client's site answers the browser, and
// never the chart.
import {readFileSync} from 'node:fs';
import https from 'node:https';
import {fileURLToPath} from 'node:url';
import {dirname,join} from 'node:path';
import {World,Browser} from '../../lab/world.mjs';
import {compileImage} from '../../lab/charts.mjs';
import {mcpAgent,relyingParty} from '../../lab/agents.mjs';
import {Device} from '../../lab/devices.mjs';
import {networkFetch} from '../client-probes.mjs';

const root=join(dirname(fileURLToPath(import.meta.url)),'..','..');
const PUBLIC_ADDRESS='203.0.113.80';
// The charts each role's parties run (every host the world makes attaches each chart of its image).
const CHARTS={'oauth-client':['oauth-client.scxml'],'mcp-client':['mcp-client.scxml','client-metadata-document.scxml'],'relying-party':['rp-discovery.scxml','oidc-rp.scxml','oidc-rp-id-token.scxml'],'native-application':['mcp-client.scxml']};
const images=new Map();

const rewriteLocation=(response,change)=>{
  const key=Object.keys(response.headers||{}).find(k=>k.toLowerCase()==='location');
  if(!key)return response;const url=new URL(response.headers[key]);change(url.searchParams,url);response.headers[key]=url.href;return response;
};
const json=text=>{try{return JSON.parse(text)}catch{return null}};

/** Mutants: each breaks one thing the specifications ask of a client. */
export const mutants={
  // A client that sends no state (CSRF protection gone).
  // (Its own check of the response is bypassed too, as such a client has none.)
  'no-state':{page:(request,response)=>rewriteLocation(response,p=>p.delete('state')),callback:(request,client)=>{if(client.state)request.url.searchParams.set('state',client.state);return request}},
  // A client that sends no PKCE challenge.
  'no-pkce':{page:(request,response)=>rewriteLocation(response,p=>{p.delete('code_challenge');p.delete('code_challenge_method')})},
  // A client that downgrades to the plain method (its challenge is not the verifier, so the exchange fails, but the request shows it).
  'plain-pkce':{page:(request,response)=>rewriteLocation(response,p=>{if(p.has('code_challenge_method'))p.set('code_challenge_method','plain')})},
  // A client that drops the resource indicator from its requests.
  'no-resource':{page:(request,response)=>rewriteLocation(response,p=>p.delete('resource')),
    request:request=>{if(/x-www-form-urlencoded/.test(request.headers['content-type']||'')){const form=new URLSearchParams(request.body);form.delete('resource');request.body=form.toString()}return request}},
  // A client that sends the access token in the query instead of the header.
  'token-in-query':{request:request=>{const m=/^Bearer (.+)$/.exec(request.headers.authorization||'');if(m&&!/\/(token|revoke|register)/.test(request.url.pathname)){delete request.headers.authorization;request.url.searchParams.set('access_token',m[1])}return request}},
  // A client that does not check iss: the response is rewritten to name the issuer it expects.
  'ignore-iss':{callback:(request,client)=>{if(request.url.searchParams.has('iss'))request.url.searchParams.set('iss',client.issuer);return request}},
  // A client that does not compare state: the response is rewritten to carry the state it expects.
  'ignore-state':{callback:(request,client)=>{if(client.state)request.url.searchParams.set('state',client.state);return request}},
  // A client of several servers that does not check where the response arrived:
  // the response is delivered as if at the redirect URI the session expects.
  'ignore-redirect-uri':{callback:(request,client)=>{if(client.redirect){const expected=new URL(client.redirect);request.url.pathname=expected.pathname}return request}},
  // Relying parties whose checks of the ID token are bypassed: the crypto
  // processor of the relying party (its JOSE library) reports what the check
  // would want to see, or skips the signature.
  'rp-no-signature-check':{rp:(rp,client)=>trustClaims(rp,client,claims=>claims,{skipSignature:true})},
  'rp-ignore-nonce':{rp:(rp,client)=>trustClaims(rp,client,claims=>({...claims,nonce:client.nonce}))},
  'rp-ignore-audience':{rp:(rp,client)=>trustClaims(rp,client,claims=>{const {azp,...rest}=claims;return{...rest,aud:client.clientId}})},
  'rp-ignore-expiry':{rp:(rp,client)=>trustClaims(rp,client,claims=>({...claims,exp:Math.floor(Date.now()/1000)+300}))},
  'rp-ignore-issuer':{rp:(rp,client)=>trustClaims(rp,client,claims=>({...claims,iss:rp.processors.upstream?.issuer}))},
  // A relying party that does not compare at_hash and c_hash: its hash function answers what the ID token says.
  'rp-ignore-hashes':{rp:(rp,client)=>{trustClaims(rp,client,claims=>claims);const receive=rp.processors.receive.bind(rp.processors);
    rp.processors.receive=async(type,event,d,session)=>type==='urn:corpo:crypto'&&event==='oidc-hash'&&client.lastClaims?['oidc-hash.ok',{digest:String(d.value).startsWith('code-')?client.lastClaims.c_hash:client.lastClaims.at_hash}]:receive(type,event,d,session)}},
  // A relying party that does not compare the UserInfo sub with the ID token's.
  'rp-ignore-userinfo-subject':{rp:(rp,client)=>{trustClaims(rp,client,claims=>claims);const receive=rp.processors.receive.bind(rp.processors);
    rp.processors.receive=async(type,event,d,session)=>{const result=await receive(type,event,d,session);if(type==='urn:corpo:client'&&/\/userinfo$/.test(d.url||'')&&result?.[1]?.body?.sub&&client.lastClaims)result[1].body.sub=client.lastClaims.sub;return result}}},
  // A relying party whose identifier form has no CSRF protection: the forged post carries the form's token.
  'rp-no-csrf':{rp:()=>{},form:(request,client)=>{if(client.csrf&&/\/discover$/.test(new URL(request.url).pathname)){const form=new URLSearchParams(request.body);form.set('csrf',client.csrf);return{...request,body:form.toString()}}return request}},
  // Native apps that break RFC 8252 / OAuth 2.1 10: each a change to what the
  // app asks of its platform (the device's API), or to what leaves the device.
  // An app that shows the authorization page in a web view it embeds: a fresh
  // browser of its own, sharing nothing with the system browser.
  'embedded-webview':{platform:(perform,device,app)=>async(event,d)=>{if(event!=='open')return perform(event,d);const view=new Browser(device.world,device.name+' (web view of '+app.id+')',new Map(),device);device.opened.push({app:app.id,url:d.url,mode:'embedded-webview'});device.navigations.push(view.open(d.url).catch(()=>{}));return['open.ok',{mode:d.mode}]}},
  // An app that listens on every interface instead of the loopback interface.
  'listen-all-interfaces':{platform:perform=>async(event,d)=>{if(event!=='listen')return perform(event,d);const [name,reply]=await perform(event,{...d,addresses:[...d.addresses,'0.0.0.0']});return[name,{...reply,bound:reply.bound.filter(a=>a!=='0.0.0.0')}]}},
  // An app that leaves its loopback port open after the response.
  'port-left-open':{platform:perform=>async(event,d)=>event==='close'?['close.ok',{}]:perform(event,d)},
  // An app that binds IPv4 only, assuming the device has it.
  'ipv4-only':{platform:perform=>async(event,d)=>perform(event,event==='listen'?{...d,addresses:['127.0.0.1']}:d)},
  // An app that writes localhost in its redirect URIs instead of the loopback IP literal.
  'loopback-localhost':{request:request=>rewriteRedirects(request,uri=>uri.replace('http://127.0.0.1','http://localhost').replace('http://[::1]','http://localhost'))},
  // An app whose private-use scheme is not a domain it controls, reversed.
  'non-reverse-scheme':{request:request=>rewriteRedirects(request,uri=>uri.replace(/^[a-z][a-z0-9.+-]*:\/oauth\/callback$/,'myapp:/oauth/callback'))},
  // An MCP client that ignores the signed metadata of a protected resource.
  'drop-signed-metadata':{response:(request,response)=>{if(/oauth-protected-resource/.test(request.url.pathname)){const body=json(response.body);if(body&&body.signed_metadata){delete body.signed_metadata;response.body=JSON.stringify(body)}}return response}},
  // Publishers of a Client ID Metadata Document that break CIMD 4.1, 6.
  'document-with-secret':{published:(req,body)=>{const doc=json(body);return doc&&doc.client_id?JSON.stringify({...doc,client_secret:'published-secret'}):body}},
  'document-with-private-key':{published:(req,body)=>{const doc=json(body);if(doc?.jwks?.keys?.[0])doc.jwks.keys[0].d='private-exponent';return doc?JSON.stringify(doc):body}},
  'document-from-request':{published:(req,body)=>{const doc=json(body);return doc&&doc.client_id?JSON.stringify({...doc,client_name:'Agent for '+(req.headers['user-agent']||'')+req.url}):body}},
  // A client that skips certificate validation.
  'no-tls-validation':{verify:false},
  // A client that does not compare the metadata's issuer with the one it asked.
  'ignore-metadata-issuer':{response:(request,response)=>{if(/\/\.well-known\/(oauth-authorization-server|openid-configuration)/.test(request.url.pathname)){const body=json(response.body);if(body){body.issuer=request.url.origin+request.url.pathname.replace(/\/?\.well-known\/(oauth-authorization-server|openid-configuration)\/?/,'/').replace(/\/$/,'');response.body=JSON.stringify(body)}}return response}},
  // An MCP client that does not insist on PKCE support in the metadata.
  'ignore-pkce-metadata':{response:(request,response)=>{if(/\/\.well-known\/(oauth-authorization-server|openid-configuration)/.test(request.url.pathname)){const body=json(response.body);if(body&&!Array.isArray(body.code_challenge_methods_supported)){body.code_challenge_methods_supported=['S256'];response.body=JSON.stringify(body)}}return response}},
  // An MCP client that does not compare the protected resource metadata's resource.
  'ignore-prm-resource':{response:(request,response)=>{if(/oauth-protected-resource/.test(request.url.pathname)){const body=json(response.body);if(body){body.resource=request.url.origin+request.url.pathname.replace('/.well-known/oauth-protected-resource','');response.body=JSON.stringify(body)}}return response}},
};

/** The redirect URIs in a registration request and an authorization request, rewritten. */
function rewriteRedirects(request,change) {
  if(/\/register$/.test(request.url.pathname)&&request.body){try{const json=JSON.parse(request.body);if(Array.isArray(json.redirect_uris)){json.redirect_uris=json.redirect_uris.map(change);request.body=JSON.stringify(json)}}catch{}}
  if(request.url.searchParams.has('redirect_uri'))request.url.searchParams.set('redirect_uri',change(request.url.searchParams.get('redirect_uri')));
  if(/x-www-form-urlencoded/.test(request.headers['content-type']||'')){const form=new URLSearchParams(request.body);if(form.has('redirect_uri')){form.set('redirect_uri',change(form.get('redirect_uri')));request.body=form.toString()}}
  return request;
}

/** A relying party's crypto processor that returns the claims the mutant
    rewrites (and, with skipSignature, does not check the signature). */
function trustClaims(rp,client,rewrite,{skipSignature=false}={}) {
  const verify=rp.processors.verify.bind(rp.processors);
  rp.processors.verify=async(ref,jwt)=>{
    let result=await verify(ref,jwt);
    if(!result.valid&&skipSignature){try{const [h,c]=jwt.split('.');result={valid:true,header:JSON.parse(Buffer.from(h,'base64url')),claims:JSON.parse(Buffer.from(c,'base64url'))}}catch{return result}}
    if(!result.valid)return result;
    client.lastClaims=result.claims;
    return{...result,claims:rewrite(result.claims)};
  };
}

/** context: {role, listeners, pki, mutant, options} */
export async function createBinding({role,target=null,listeners,pki,mutant=null,datamodel=process.env.VERIFY_LAB_DATAMODEL||'quickjs',options={}}) {
  const tinyactors=await import('@tinyactors/node');
  if(!images.has(role))images.set(role,await compileImage(tinyactors,CHARTS[role]||CHARTS['oauth-client'],path=>readFileSync(join(root,path),'utf8')));
  const world=new World({tinyactors,image:images.get(role),datamodel});
  // The client's clock is the real one: the verifier mints times from it.
  world.time=Math.floor(Date.now()/1000);
  if(process.env.VERIFY_LAB_TRACE)world.subscribe(e=>{if(['request','response','os','tls-refused','client-refused','effect'].includes(e.kind))process.stderr.write('[lab] '+e.kind+' '+(e.from||e.party||e.device||'')+' '+(e.method||'')+' '+(e.to||'')+(e.path||'').slice(0,80)+' '+(e.status||'')+' '+(e.message||e.reason||e.event||'')+'\n')});
  const broken=mutant?mutants[mutant]:{};if(mutant&&!broken)throw Error('No mutant '+mutant);
  const send=networkFetch(listeners,{ca:pki.ca,verify:broken.verify!==false});
  const bridged=new Set();let counter=0,session=null;
  // Every listener's origin is a site of the world whose requests leave through the bridge.
  const sync=()=>{
    for(const {origin,host} of Object.values(listeners.open())){
      if(bridged.has(origin))continue;bridged.add(origin);
      if(!/^[0-9.]+$/.test(host))world.dns(host,PUBLIC_ADDRESS);
      world.site(origin,async request=>{
        let outgoing={...request,url:new URL(request.url.href),headers:{...request.headers}};
        if(broken.request)outgoing=broken.request(outgoing);
        const {host:_,...headers}=outgoing.headers;
        const response=await send(outgoing.url.href,{method:outgoing.method,headers,body:outgoing.body});
        return broken.response?broken.response(outgoing,response):response;
      });
    }
  };
  let action='';
  const reported=(ok,report)=>['client-driver.reported',{action,ok,report}];
  // The cookies the client's site gave the person's browser (what a browser
  // binding can always report), for the check that tokens are not stored there.
  const report=page=>{const body=typeof page.body==='string'?(json(page.body)??page.body.slice(0,2000)):page.body;return reported(page.status===200,{status:page.status,url:page.url,body:body??null,...(session?.browser&&session.origin?{cookies:session.browser.cookies(session.origin)}:{})})};
  const navigate=async(browser,url,options)=>{try{return report(await browser.open(url,options))}catch(error){return reported(false,{status:0,url,body:null,error:String(error.message||error).slice(0,300)})}};
  const watchCallbacks=(origin,client)=>{
    // The client's own site, seen from the browser: a mutant may change what the
    // client answers (page) or what reaches its redirect URI (callback).
    if(!broken.page&&!broken.callback&&!broken.rp&&!broken.form)return;
    world.tamper(origin,{
      request:request=>{if(broken.form)request=broken.form(request,client);const url=new URL(request.url);if(broken.callback&&/\/callback/.test(url.pathname)){const changed=broken.callback({...request,url},client);return{...request,url:changed.url.href}}return request},
      response:(request,response)=>{
        const csrf=typeof response.body==='string'&&/name="csrf" value="([^"]*)"/.exec(response.body);if(csrf)client.csrf=csrf[1];
        if(broken.page){const location=Object.entries(response.headers||{}).find(([k])=>k.toLowerCase()==='location')?.[1];if(location&&!location.startsWith(origin)){const p=new URL(location).searchParams;client.state=p.get('state');client.redirect=p.get('redirect_uri');client.nonce=p.get('nonce');client.clientId=p.get('client_id');return broken.page(request,response)}}
        else{const location=Object.entries(response.headers||{}).find(([k])=>k.toLowerCase()==='location')?.[1];if(location&&!location.startsWith(origin)){const p=new URL(location).searchParams;client.state=p.get('state');client.redirect=p.get('redirect_uri');client.nonce=p.get('nonce');client.clientId=p.get('client_id')}}
        return response;
      }});
  };
  async function perform(event,command) {
    if(event!=='client-driver.command')throw Error('client-driver: unknown request '+event);
    // Another host of the device's local network tries the app's port: answered
    // at once, also while a flow is under way (the port is open only then).
    if(command.action==='probe-port'){const port=Number(command.parameters?.port);return['client-driver.reported',{...(command.label!==undefined?{label:command.label}:{}),action:'probe-port',ok:!!session?.device,report:{status:0,url:'',body:null,port,reachableFromNetwork:session?.device?session.device.reachableFromNetwork(port):null,openOnLoopback:session?.device?session.device.open(port).length>0:null}}]}
    // The client's wall clock follows the real one (the lab's processors read world.now()).
    world.time=Math.floor(Date.now()/1000);
    sync();action=command.action;const data=command.parameters||{};
    if(action==='start-flow'){
      // The last round's client is done with: its hosts are closed, so a run
      // of many rounds holds one client's actors at a time.
      if(!data.sameDevice){for(const host of world.clientHosts||[])await host.close();world.clientHosts=[];for(const client of world.clients?.values()||[])await client.host.close();world.clients?.clear()}
      const n=++counter;
      if(role==='oauth-client'){
        const origin='https://app-'+n+'.client.lab',client={issuer:data.issuer,state:null};
        watchCallbacks(origin,client);
        try{await world.client(origin,{issuer:data.issuer,...(data.issuers?{issuers:data.issuers}:{}),resource:data.resource,scope:data.scope||'mcp:read',confidential:options.confidential??(target?.features||[]).includes('confidential-client'),name:options.name||'Verified client'})}
        catch(error){session=null;return reported(false,{status:0,url:origin,body:null,error:'The client could not be set up: '+String(error.message||error).slice(0,300)})}
        const browser=world.browser('person-'+n);session={origin,browser};
        return navigate(browser,origin+'/login'+(data.issuers?'?issuer='+encodeURIComponent(data.issuer):''));
      }
      if(role==='mcp-client'){
        const origin='https://agent-'+n+'.client.lab',client={issuer:data.issuer||'',state:null};
        watchCallbacks(origin,client);
        await mcpAgent(world,origin,{kind:'web',name:options.name||'Verified agent',software:options.software||((target?.features||[]).includes('software-id')?{id:'0b6f2e8c-verified-agent',version:'1.0.0'}:null),offlineAccess:options.offlineAccess!==false,...(data.cimd&&(target?.features||[]).includes('client-id-metadata-document')?{cimd:true}:{}),...(data.privateKeyJwt&&(target?.features||[]).includes('private-key-jwt')?{privateKeyJwt:true}:{}),...(data.metadataSigners&&(target?.features||[]).includes('signed-metadata')?{metadataSigners:data.metadataSigners}:{}),...(data.preregistered?{clients:data.preregistered}:{})});
        const browser=world.browser('person-'+n);session={origin,browser,resource:data.resource,tool:data.tool||'whoami'};
        return navigate(browser,origin+'/start?'+new URLSearchParams({resource:data.resource,tool:data.tool||'whoami'}));
      }
      if(role==='relying-party'){
        const origin='https://rp-'+n+'.client.lab',client={issuer:data.issuer||'',state:null};
        watchCallbacks(origin,client);
        const rp=await relyingParty(world,origin,{issuer:data.issuer||null,responseType:data.responseType||'id_token token'});
        broken.rp?.(rp,client);
        const browser=world.browser('person-'+n);session={origin,browser};
        if(!data.identifier)return navigate(browser,origin+'/');
        // Issuer discovery: the person enters the identifier in the site's form
        // (forgeCsrf: a form posted from another site, without the form's token).
        let csrf='';try{await browser.open(origin+'/');csrf=browser.forms().find(f=>'csrf' in f.fields)?.fields.csrf||''}catch{}
        return navigate(browser,origin+'/discover',{method:'POST',form:{csrf:data.forgeCsrf?'forged':csrf,identifier:data.identifier}});
      }
      if(role==='native-application'){
        // A native MCP agent on a device of the lab (lab/devices.mjs): its
        // platform opens the authorization request in a user agent and hands
        // the redirect back. sameDevice reuses the device (and its browser) and
        // the app, for a second authorization.
        if(!(data.sameDevice&&session?.device)){
          const domain='app-'+n+'.client.lab',origin='https://'+domain,reverse=domain.split('.').reverse().join('.');
          const device=new Device(world,'device-'+n,{ipv4:data.device?.ipv4!==false,ipv6:data.device?.ipv6!==false,inAppTabs:!!data.device?.inAppTabs,appLinks:data.redirect==='claimed-https'});
          if(broken.platform){const platform=device.platform.bind(device);device.platform=app=>{const p=platform(app);return{perform:broken.platform(p.perform.bind(p),device,app)}}}
          const agent=await mcpAgent(world,origin,{kind:'native',device,appId:domain,name:options.name||'Verified native agent',schemes:data.redirect==='scheme'?[reverse]:[],claimedHttps:data.redirect==='claimed-https'?origin+'/oauth/callback':null});
          session={origin,device,agent,domain,resource:data.resource,tool:data.tool||'whoami'};
        }
        try{
          const call=await session.agent.call(data.resource||session.resource,data.tool||session.tool),result=await call.result;await session.device.settled();
          const opened=session.device.opened.at(-1);
          return reported(result.status===200,{status:result.status,url:'',body:result.body??null,app:{id:session.domain,domain:session.domain},userAgent:opened?{mode:opened.mode}:null});
        }catch(error){return reported(false,{status:0,url:'',body:null,error:String(error.message||error).slice(0,300)})}
      }
      throw Error('The lab driver drives no '+role);
    }
    if(!session)return reported(false,{status:0,url:'',body:null,error:'No session'});
    // A native app's device: its user agent opens a URL (an old redirect URI, to
    // see whether the app's port is still open), or another host of the local
    // network tries the app's port.
    if(action==='open-url'&&session.device){try{const page=await session.device.browser.open(data.url);return reported(page.status===200,{status:page.status,url:data.url,body:typeof page.body==='string'?page.body.slice(0,300):page.body})}catch(error){return reported(false,{status:0,url:data.url,body:null,error:String(error.message||error)})}}

    // The person enters, on the page the MCP client shows, a client they registered themselves.
    if(action==='enter-client-information'){try{return report(await session.browser.submit('Save',{client_id:data.client_id||'',client_secret:data.client_secret||''}))}catch(error){return reported(false,{status:0,url:'',body:null,error:String(error.message||error).slice(0,300)})}}
    if(action==='call-resource'){
      if(role==='mcp-client')return navigate(session.browser,session.origin+'/start?'+new URLSearchParams({resource:data.resource||session.resource,tool:data.tool||session.tool}));
      return navigate(session.browser,session.origin+'/call?'+new URLSearchParams({tool:data.tool||'whoami'}));
    }
    if(action==='log-out'){
      if(role==='mcp-client')return reported(false,{status:0,url:'',body:null,error:'An MCP agent has no sign-out'});
      return navigate(session.browser,session.origin+'/logout');
    }
    return reported(false,{status:0,url:'',body:null,error:'This client offers no '+action+' of its own'});
  }
  // The client's own sites, as the network sees them: a real HTTPS server (the
  // test CA's certificate for *.client.lab) that hands each request to the lab
  // site of its host name, so the verifier reads what a client publishes (its
  // Client ID Metadata Document) as anyone would. connect is where the
  // verifier's http probe dials a *.client.lab name.
  const gateway=https.createServer(pki.trusted,async(req,res)=>{
    const chunks=[];for await(const chunk of req)chunks.push(chunk);
    const headers=Object.fromEntries(Object.entries(req.headers).filter(([k])=>!['host','connection','content-length'].includes(k)));
    try{
      const reply=await world.fetch('https://'+req.headers.host+req.url,{method:req.method,headers,from:'verifier',...(chunks.length?{}:{})});
      const type=Object.entries(reply.headers||{}).find(([k])=>k.toLowerCase()==='content-type')?.[1];
      let body=typeof reply.body==='string'?reply.body:JSON.stringify(reply.body);
      if(broken.published)body=broken.published(req,body);
      res.writeHead(reply.status||502,type?{'Content-Type':type}:{});res.end(body);
    }catch(error){res.writeHead(502);res.end(String(error.message||error))}
  });
  await new Promise(resolve=>gateway.listen(0,'127.0.0.1',resolve));
  const gatewayAt='127.0.0.1:'+gateway.address().port;
  const connect=new Proxy({},{get:(target,key)=>typeof key==='string'&&/\.client\.lab:443$/.test(key)?gatewayAt:undefined});
  return {perform,world,connect,close:async()=>{gateway.closeAllConnections();gateway.close();await world.close()}};
}
