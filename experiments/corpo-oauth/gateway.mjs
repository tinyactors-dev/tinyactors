// The HTTP boundary of the provider, free of Node: which chart a request starts or
// continues, the browser binding, the authorization flows waiting for the browser,
// and how a chart's response is rendered. server.mjs puts it behind Node's HTTP
// server; the lab puts it behind its simulated network. Everything that differs
// between them is an option of createGateway.
import {formParameters, credentials, strictJSON, bearerToken} from './protocol/transport-core.mjs';
const htmlEscape=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;').replaceAll("'",'&#39;');
const concatenate=chunks=>{const out=new Uint8Array(chunks.reduce((n,c)=>n+c.length,0));let at=0;for(const c of chunks){out.set(c,at);at+=c.length}return out};

export function providerMetadata(c) {
  const metadata={issuer:c.issuer,authorization_endpoint:c.issuer+'/authorize',token_endpoint:c.issuer+'/token',registration_endpoint:c.issuer+'/register',jwks_uri:c.issuer+'/jwks',response_types_supported:c.features.responseTypes,grant_types_supported:c.features.grantTypes,code_challenge_methods_supported:['S256'],token_endpoint_auth_methods_supported:['none','client_secret_basic','client_secret_post'],revocation_endpoint_auth_methods_supported:['none','client_secret_basic','client_secret_post'],introspection_endpoint_auth_methods_supported:['client_secret_basic','client_secret_post'],scopes_supported:c.features.scopes,revocation_endpoint:c.issuer+'/revoke',introspection_endpoint:c.issuer+'/introspect',response_modes_supported:c.features.implicit?['query','fragment','form_post']:['query','form_post'],authorization_response_iss_parameter_supported:true,client_id_metadata_document_supported:true};
  if(c.features.oidc)Object.assign(metadata,{userinfo_endpoint:c.issuer+'/userinfo',claims_parameter_supported:false,request_parameter_supported:c.features.requestObjects,request_uri_parameter_supported:c.features.requestObjects,require_request_uri_registration:c.features.requestObjects,...(c.features.requestObjects?{request_object_signing_alg_values_supported:['none','RS256']}:{}),acr_values_supported:['0'],claims_supported:['acr','iss','sub','aud','exp','iat','auth_time','nonce'],subject_types_supported:['public'],id_token_signing_alg_values_supported:['RS256']});
  // Optional token-side features of the issuer's profile (tokens stream).
  const optional=c.features.optional||[];
  // OpenID features of the issuer's profile (oidc stream): the claims parameter, the
  // Standard Claims of the profile's scopes, pairwise subjects. (The JWE algorithm
  // lists are the registration stream's, below; the charts support a superset.)
  if(c.features.oidc){
    if(optional.includes('claims-parameter'))metadata.claims_parameter_supported=true;
    const standard={profile:['name','family_name','given_name','middle_name','nickname','preferred_username','profile','picture','website','gender','birthdate','zoneinfo','locale','updated_at'],email:['email','email_verified'],address:['address'],phone:['phone_number','phone_number_verified']};
    for(const scope of c.features.scopes)for(const name of standard[scope]||[])if(!metadata.claims_supported.includes(name))metadata.claims_supported=[...metadata.claims_supported,name];
    if(optional.includes('pairwise-subjects'))metadata.subject_types_supported=['public','pairwise'];
    if(optional.includes('client-secret-jose'))metadata.id_token_signing_alg_values_supported=[...metadata.id_token_signing_alg_values_supported,'HS256'];
  }
  if(optional.includes('dpop-refresh-binding'))metadata.dpop_signing_alg_values_supported=['RS256'];
  if(optional.includes('pkce-plain-migration'))metadata.code_challenge_methods_supported=['S256','plain'];
  if(optional.includes('web-message')&&!metadata.response_modes_supported.includes('web_message'))metadata.response_modes_supported=[...metadata.response_modes_supported,'web_message'];
  // Optional registration and discovery features (registration stream). The
  // algorithm lists are protocol/policy.js's joseOffered, which registration checks.
  if(optional.includes('jwt-client-authentication'))for(const endpoint of ['token_endpoint','revocation_endpoint','introspection_endpoint'])Object.assign(metadata,{[endpoint+'_auth_methods_supported']:[...metadata[endpoint+'_auth_methods_supported'],'private_key_jwt','client_secret_jwt'],[endpoint+'_auth_signing_alg_values_supported']:['RS256','HS256']});
  if(c.features.oidc){
    const keyManagement=['RSA-OAEP-256','ECDH-ES',...(optional.includes('client-secret-jose')?['dir']:[])],contentEncryption=['A128CBC-HS256','A256CBC-HS512','A128GCM','A256GCM'];
    if(optional.includes('id-token-encryption'))Object.assign(metadata,{id_token_encryption_alg_values_supported:keyManagement,id_token_encryption_enc_values_supported:contentEncryption});
    if(optional.includes('userinfo-signing'))metadata.userinfo_signing_alg_values_supported=['RS256'];
    if(optional.includes('userinfo-encryption'))Object.assign(metadata,{userinfo_encryption_alg_values_supported:keyManagement,userinfo_encryption_enc_values_supported:contentEncryption});
    if(optional.includes('request-object-encryption')&&c.features.requestObjects)Object.assign(metadata,{request_object_encryption_alg_values_supported:['RSA-OAEP-256'],request_object_encryption_enc_values_supported:contentEncryption});
    if(optional.includes('optional-provider-metadata'))metadata.display_values_supported=['page'];
    // OIDC Discovery 3: the languages of Claim values (claims_locales, OIDC Core 5.2), those the accounts hold.
    if(optional.includes('claims-languages'))metadata.claims_locales_supported=Array.isArray(c.claimsLocales)?c.claimsLocales:['en'];
  }
  if(optional.includes('optional-provider-metadata'))Object.assign(metadata,{service_documentation:c.issuer+'/docs',op_policy_uri:c.issuer+'/policy',op_tos_uri:c.issuer+'/terms'});
  if(optional.includes('localized-metadata'))metadata.ui_locales_supported=userInterfaceLocales;
  // RFC 8628 4: the device authorization endpoint of the device grant (final-flows stream).
  if(optional.includes('device-authorization-grant')&&c.features.grantTypes.includes('urn:ietf:params:oauth:grant-type:device_code'))metadata.device_authorization_endpoint=c.issuer+'/device_authorization';
  // Transport and cryptography features (final-transport stream): ES256 (RFC 7518
  // 3.4) for ID tokens and client assertions, mutual-TLS client authentication and
  // certificate-bound access tokens (RFC 8705 3.3), DPoP-bound access tokens
  // (RFC 9449 5.1), and attestation-based client authentication.
  if(optional.includes('es256-signing')){
    if(metadata.id_token_signing_alg_values_supported)metadata.id_token_signing_alg_values_supported=[...metadata.id_token_signing_alg_values_supported,'ES256'];
    for(const endpoint of ['token_endpoint','revocation_endpoint','introspection_endpoint'])if(metadata[endpoint+'_auth_signing_alg_values_supported'])metadata[endpoint+'_auth_signing_alg_values_supported']=[...metadata[endpoint+'_auth_signing_alg_values_supported'],'ES256'];
  }
  if(optional.includes('mtls-client-auth')){for(const endpoint of ['token_endpoint','revocation_endpoint','introspection_endpoint'])metadata[endpoint+'_auth_methods_supported']=[...metadata[endpoint+'_auth_methods_supported'],'tls_client_auth'];metadata.tls_client_certificate_bound_access_tokens=true}
  if(optional.includes('dpop-access-binding'))metadata.dpop_signing_alg_values_supported=['RS256'];
  if(optional.includes('client-attestation'))Object.assign(metadata,{client_attestation_signing_alg_values_supported:optional.includes('es256-signing')?['RS256','ES256']:['RS256'],client_attestation_pop_signing_alg_values_supported:optional.includes('es256-signing')?['RS256','ES256']:['RS256']});
  // draft-ietf-oauth-attestation-based-client-auth-12 (ledger stream): the two
  // attestation client authentication methods (section 10.1), the challenge
  // endpoint (section 7.3), and, where the deployment trusts attesters and so asks
  // some clients for an attestation, the proof methods it accepts beside "none"
  // (section 10.2: the others may omit it).
  if(optional.includes('client-attestation')){
    for(const endpoint of ['token_endpoint','revocation_endpoint','introspection_endpoint'])metadata[endpoint+'_auth_methods_supported']=[...metadata[endpoint+'_auth_methods_supported'],'attest_jwt_client_auth',...(optional.some(f=>['dpop-access-binding','dpop-refresh-binding'].includes(f))&&endpoint==='token_endpoint'?['attest_jwt_client_auth_dpop']:[])];
    metadata.challenge_endpoint=c.issuer+'/challenge';
    if(Array.isArray(c.clientAttesters)&&c.clientAttesters.length)metadata.client_attestation_pop_methods_supported=['attestation_pop_jwt',...(optional.some(f=>['dpop-access-binding','dpop-refresh-binding'].includes(f))?['dpop_combined']:[]),'none'];
  }
  // RFC 9101 10.5: a deployment that requires signed Request Objects of every client says so.
  if(optional.includes('jwt-secured-authorization-request')&&c.requireSignedRequestObject===true)metadata.require_signed_request_object=true;
  return metadata;
}
// The languages of the pages this issuer shows people (consent, documentation).
export const userInterfaceLocales=['en','fr'];
// The protected resource's metadata (RFC 9728 2), with the optional members the
// issuer's profile offers: human-readable members, with language-tagged ones
// beside the untagged (RFC 9728 2.1), and further parameters.
export function resourceMetadata(c) {
  const optional=c.features.optional||[],metadata={resource:c.resource,authorization_servers:[c.issuer],scopes_supported:['mcp:read'],bearer_methods_supported:['header']};
  if(optional.includes('optional-provider-metadata'))Object.assign(metadata,{resource_documentation:c.issuer+'/docs#resource',resource_policy_uri:c.issuer+'/policy',resource_tos_uri:c.issuer+'/terms',dpop_bound_access_tokens_required:false,tls_client_certificate_bound_access_tokens:false});
  // RFC 9728 2: the sender constraints the resource honours (final-transport stream).
  if(optional.includes('dpop-access-binding'))metadata.dpop_signing_alg_values_supported=['RS256'];
  if(optional.includes('mtls-client-auth'))metadata.tls_client_certificate_bound_access_tokens=true;
  if(optional.includes('localized-metadata'))Object.assign(metadata,{resource_name:'Corpo MCP server','resource_name#en':'Corpo MCP server','resource_name#fr':'Serveur MCP Corpo'},optional.includes('optional-provider-metadata')?{'resource_documentation#fr':c.issuer+'/docs?ui_locales=fr#resource'}:{});
  return metadata;
}
// RFC 8414 2.1 and RFC 9728 2.2: the metadata as claims of a JWT this issuer
// signs, with an iss, and without a signed_metadata claim of its own.
async function signedMetadata(metadata,c,adapters) {
  const claims={...metadata,iss:c.issuer,iat:c.now};delete claims.signed_metadata;
  const [event,data]=await adapters.perform('urn:corpo:crypto','sign',{keyRef:'corpo',claims,type:'JWT'});
  if(event!=='sign.ok'||typeof data?.jwt!=='string')throw Error('Metadata signing failed');
  return {...metadata,signed_metadata:data.jwt};
}

/* Options:
   origin()            the issuer's public origin
   cfg()               the configuration a chart is spawned with
   random()            an unguessable identifier
   digest(text)        a hex digest (audit records name peers by it)
   privateAddress(h)   whether a host name is a non-public IP address
   allowedHosts()      Host header values accepted beside the origin's
   inspectorKeyMatches(key) | null   the runtime inspector's key check
   fixtureGoogle       whether the local Google fixture answers /__mock/google
   registrationRequestsPerMinute, registrationConcurrentLimit
   actorRuntime, authorizationProfile   labels for the inspector
   log(message)        where failures are reported
   clientCertificate(req) | undefined   the client certificate the TLS handshake
                       proved, {thumbprint, subject, dnsNames, trusted}, or null
   The processors are made with gateway.hooks, then attach({host,adapters}). */
// RFC 9449 4.3: "There is not more than one DPoP HTTP request header field."
// Node joins repeated fields with ", " (a JWT holds neither a comma nor a space);
// rawHeaders counts them where the request has them. A repeated field is passed
// on as an empty proof, which every chart refuses as invalid_dpop_proof.
export function dpopHeader(req) {
  const value=req.headers.dpop;if(value===undefined)return undefined;
  const fields=(req.rawHeaders||[]).filter((name,i)=>i%2===0&&String(name).toLowerCase()==='dpop').length;
  return fields>1||Array.isArray(value)||typeof value!=='string'||/[,\s]/.test(value)?'':value;
}
// draft-ietf-oauth-attestation-based-client-auth-12 5.1, 5.2 and 6.1: each header
// is one Structured Field Item of type Token (RFC 9651 3.3.4) without parameters,
// present precisely once. Anything else is passed on as an empty JWT, which
// client-auth.scxml refuses.
export function attestationHeader(req,name) {
  const value=req.headers[name];if(value===undefined)return undefined;
  const fields=(req.rawHeaders||[]).filter((field,i)=>i%2===0&&String(field).toLowerCase()===name).length;
  return fields>1||typeof value!=='string'||!/^[A-Za-z*][!#$%&'*+.^_`|~0-9A-Za-z:/-]*$/.test(value.trim())?'':value.trim();
}
export function createGateway(o) {
  const origin=o.origin;
  const upstreamAuthorization=()=>{const c=o.cfg();return new URL(c.googleAuthorization).origin+'/'};
  const flows=new Map(),states=new Map(),pending=new Map(),actorBindings=new Map(),registrationPeers=new Map(),cleanPages=new Map();let activeRegistrations=0,closing=false;const stopping=new Set(),runtimeAudit=[];
  let host,adapters;
  const forgetActor=actor=>{
    if(actor===undefined)return;
    for(const [flow,target] of flows)if(target===actor)flows.delete(flow);
    for(const [state,target] of states)if(target===actor)states.delete(state);
    actorBindings.delete(actor);
  };
  const stopActor=actor=>{
    if(actor===undefined)return;
    forgetActor(actor);
    // Responses can arrive while the runtime is delivering an effect. Stop on
    // the next microtask instead of re-entering its current transition.
    const task=Promise.resolve().then(()=>host.stop(actor)).catch(error=>{
      if(!closing)o.log(JSON.stringify({event:'oauth.actor_stop_failed'}));
    }).finally(()=>stopping.delete(task));stopping.add(task);
  };
  const hooks={
    onAudit:event=>{runtimeAudit.push({...event,peer:undefined,peerHash:o.digest(event.peer||'').slice(0,16)});if(runtimeAudit.length>100)runtimeAudit.shift()},
    onExpired:({flow})=>stopActor(flows.get(flow)),
    onResponse:r=>{
      const target=pending.get(r.requestId);if(!target)return;
      if(!target.ready){target.earlyResponse??=r;return;}
      pending.delete(r.requestId);clearTimeout(target.timer);
      const {res,actor}=target;let headers={...r.headers,'Cache-Control':'no-store','Pragma':'no-cache','Referrer-Policy':'no-referrer','X-Content-Type-Options':'nosniff'};
      if(headers.Location?.startsWith(upstreamAuthorization())&&r.body?.view!=='authentication_redirect') {
        const url=new URL(headers.Location);states.set(url.searchParams.get('state'),actor);
        if(o.fixtureGoogle)headers.Location=origin()+'/__mock/google?'+url.searchParams;
      }
      if(r.body?.view==='authentication_redirect'&&typeof r.body.state==='string')states.set(r.body.state,actor);
      let body=r.body;
      if(body?.view==='authorization_error'){
        headers['Content-Type']='text/html; charset=utf-8';
        const destination=new URL(body.action),host=destination.hostname||destination.protocol;
        const continuation=body.mode==='form_post'?'<form method="post" action="'+htmlEscape(body.action)+'">'+Object.entries(body.fields||{}).map(([key,value])=>'<input type="hidden" name="'+htmlEscape(key)+'" value="'+htmlEscape(value)+'">').join('')+'<button>Continue to '+htmlEscape(host)+'</button></form>':'<p><a rel="noreferrer" href="'+htmlEscape(body.continueUri)+'">Continue to '+htmlEscape(host)+'</a></p>';
        body='<!doctype html><title>Authorization could not continue</title><h1>Authorization could not continue</h1><p>This application has not been verified. Check the destination before continuing.</p><p>Destination host: <strong>'+htmlEscape(host)+'</strong></p><p>Destination URI: '+htmlEscape(body.action)+'</p>'+continuation;
      }
      if(body?.view==='authentication_redirect')body='';
      // A client's logo, kept by this issuer (charts/logo.scxml): its bytes, its media type, never sniffed.
      if(body?.view==='image'){headers['Content-Type']=body.type;body=Uint8Array.from(atob(body.data),c=>c.charCodeAt(0));}
      if(body?.view==='logged_out'){
        headers['Set-Cookie']=(origin().startsWith('https:')?'__Host-corpo_browser':'corpo_browser')+'=; Max-Age=0; HttpOnly; SameSite=Lax; Path=/'+(origin().startsWith('https:')?'; Secure':'');
        body='';
      }
      if(body?.view==='grants'){
        headers['Content-Type']='text/html; charset=utf-8';
        const date=value=>typeof value==='number'&&Number.isFinite(value)?new Date(value*1000).toISOString():'Not recorded';
        const entries=(body.grants||[]).map(grant=>'<li><p>Application: <strong>'+htmlEscape(grant.client_id)+'</strong></p><p>Resource: '+htmlEscape(grant.resource)+'<br>Scope: '+htmlEscape(grant.scope)+'<br>Approved: '+htmlEscape(date(grant.created_at))+'<br>Expires: '+htmlEscape(date(grant.expires))+'</p><form method="post" action="/grants/revoke"><input type="hidden" name="csrf" value="'+htmlEscape(body.csrf)+'"><input type="hidden" name="family" value="'+htmlEscape(grant.id)+'"><button>Revoke this approval</button></form></li>').join('');
        const next=body.truncated&&body.nextCursor?'<p><a href="/grants?cursor='+encodeURIComponent(body.nextCursor)+'">Next page</a></p>':'';
        body='<!doctype html><meta charset="utf-8"><title>Your approved access</title><h1>Your approved access</h1><p>Revoking an approval stops its access and refresh tokens and requires fresh consent before silent reuse. Other approvals are listed separately.</p>'+(entries?'<ul>'+entries+'</ul>':'<p>No active approvals on this page.</p>')+next+'<form method="post" action="/logout"><input type="hidden" name="csrf" value="'+htmlEscape(body.csrf)+'"><button>Sign out</button></form>';
      }
      // RFC 9700 4.16 (web-message): the response posted to the opener at the one
      // origin the chart named (the registered redirect's), never "*". The message is
      // inert JSON the script reads; nothing of it is interpolated into code.
      if(body?.view==='web_message'){headers['Content-Type']='text/html; charset=utf-8';const message=JSON.stringify({type:'authorization_response',response:body.fields}).replaceAll('<','\\u003c');body='<!doctype html><title>Returning to the application</title><script type="application/json" id="authorization-response" data-target-origin="'+htmlEscape(body.targetOrigin)+'">'+message+'</script><script>(function(){var d=document.getElementById("authorization-response");window.opener.postMessage(JSON.parse(d.textContent),d.getAttribute("data-target-origin"));window.close();})()</script>';}
      // RFC 8628 3.3: the device grant's verification pages (charts/device-verification.scxml).
      if(body?.view==='device_code'){headers['Content-Type']='text/html; charset=utf-8';const why={invalid_user_code:'That code is not one we know. Check the code your device shows.',expired_user_code:'That code has expired or was already used. Start again on your device.',slow_down:'Too many codes were tried from this browser. Wait a minute, then try again.'}[body.error];body='<!doctype html><meta charset="utf-8"><title>Connect a device</title><h1>Connect a device</h1>'+(why?'<p class="error" data-error="'+htmlEscape(body.error)+'">'+htmlEscape(why)+'</p>':'')+'<p>Enter the code your device shows.</p><form method="post" action="/device"><input name="user_code" value="" autocomplete="off"><button>Continue</button></form>';}
      if(body?.view==='device_consent'){headers['Content-Type']='text/html; charset=utf-8';body='<!doctype html><meta charset="utf-8"><title>Connect '+htmlEscape(body.clientName)+'</title><h1>Connect '+htmlEscape(body.clientName)+'?</h1><p class="client-metadata-warning">Only continue if you started this on your own device and it shows this code:</p><p class="user-code"><strong>'+htmlEscape(body.userCode)+'</strong></p><p>Access: '+htmlEscape(body.scope)+' on '+htmlEscape(body.resource)+'</p><form method="post" action="/consent"><input type="hidden" name="flow" value="'+htmlEscape(body.flow)+'"><input type="hidden" name="csrf" value="'+htmlEscape(body.csrf)+'"><button name="approve" value="yes">Allow</button><button name="approve" value="no">Deny</button></form>';}
      if(body?.view==='device_decided'){headers['Content-Type']='text/html; charset=utf-8';body='<!doctype html><meta charset="utf-8"><title>Device '+(body.approved?'connected':'not connected')+'</title><h1>'+(body.approved?'Device connected':'Device not connected')+'</h1><p data-approved="'+(body.approved?'true':'false')+'">'+(body.approved?'You can return to your device.':'Your device was not given access.')+'</p>';}
      if(body?.view==='form_post') {headers['Content-Type']='text/html; charset=utf-8';body='<!doctype html><title>Continue</title><form method="post" action="'+htmlEscape(body.action)+'">'+Object.entries(body.fields).map(([k,v])=>'<input type="hidden" name="'+htmlEscape(k)+'" value="'+htmlEscape(v)+'">').join('')+'<button>Continue</button></form><script>document.forms[0].submit()</script>';}
      if(body?.view==='consent') {
        headers['Content-Type']='text/html; charset=utf-8';
        const registeredRedirects=Array.isArray(body.redirectUris)?body.redirectUris:[body.redirectUri];
        const metadataLink=(label,value)=>{
          if(typeof value!=='string' || !/^https:\/\//i.test(value))return '';
          let target;try{target=new URL(value)}catch{return ''}
          const host=target.hostname.replace(/^\[|\]$/g,'');if(target.username||target.password||host==='localhost'||host.endsWith('.localhost')||host.endsWith('.local')||o.privateAddress(host))return '';
          const associated=registeredRedirects.some(redirect=>{try{const u=new URL(redirect);return u.protocol===target.protocol&&u.hostname===target.hostname}catch{return false}});
          return '<p>'+label+': <a href="'+htmlEscape(value)+'" rel="noreferrer" data-redirect-host-match="'+associated+'">'+htmlEscape(value)+'</a>'+(associated?'':' <strong class="client-link-warning">Different host or scheme from the registered redirects. This destination has not been verified.</strong>')+'</p>';
        };
        const clientWebsite=metadataLink('Client website',body.clientUri),privacyPolicy=metadataLink('Privacy policy',body.policyUri),clientTerms=metadataLink('Terms of service',body.tosUri),clientLogo=typeof body.logoImage==='string'&&body.logoImage.startsWith(origin()+'/logos/')?'<p><img src="'+htmlEscape(body.logoImage)+'" alt="Client logo" width="64" height="64"></p>':metadataLink('Client logo',body.logoUri);
        // CIMD 03: a prefetched logo comes from this issuer only.
        if(clientLogo.startsWith('<p><img'))headers['Content-Security-Policy']="frame-ancestors 'none'; base-uri 'none'; img-src 'self'";
        const lacksApplicationOrigin=!registeredRedirects.some(value=>{try{const u=new URL(value),host=u.hostname.replace(/^\[|\]$/g,'');return u.protocol==='https:'&&host!=='localhost'&&!host.endsWith('.localhost')&&!o.privateAddress(host)}catch{return false}});
        let clientOrigin='';try{const id=new URL(body.clientIdentifier);if(id.protocol==='https:')clientOrigin='<p>Application origin: <strong>'+htmlEscape(id.hostname)+'</strong></p>';}catch{}
        const french=body.locale==='fr';
        body=`<!doctype html>${french?'<html lang="fr">':''}<title>Authorize ${htmlEscape(body.clientName)}</title><h1>${french?'Autoriser':'Allow'} ${htmlEscape(body.clientName)}?</h1>${clientOrigin}${lacksApplicationOrigin?'<p class="client-origin-warning">This application has no identifiable public HTTPS redirect origin. A localhost destination does not establish the application identity; approve only if you trust the application you started.</p>':''}<p class="client-metadata-warning">Client-provided name and links have not been verified. Check the redirect destination before approving.</p><p>Access: ${htmlEscape(body.scope)} on ${htmlEscape(body.resource)}</p>${clientWebsite}${privacyPolicy}${clientTerms}${clientLogo}<p>Access lasts ${Number.isSafeInteger(body.accessTokenLifetime)?body.accessTokenLifetime:300} seconds.${body.refreshTokenLifetime>0?' This application can renew access for up to '+Math.floor(body.refreshTokenLifetime/86400)+' days; you can revoke that access.':''}</p><p>Redirect host: <strong>${htmlEscape(new URL(body.redirectUri).hostname || new URL(body.redirectUri).protocol)}</strong></p><p>Redirect URI: ${htmlEscape(body.redirectUri)}</p><form method="post" action="/consent"><input type="hidden" name="flow" value="${htmlEscape(body.flow)}"><input type="hidden" name="csrf" value="${htmlEscape(body.csrf)}"><button name="approve" value="yes">${french?'Autoriser':'Allow'}</button><button name="approve" value="no">${french?'Refuser':'Deny'}</button></form>`;
      } else if(typeof body!=='string'&&!(body instanceof Uint8Array)){headers['Content-Type']='application/json';body=JSON.stringify(body)}
      const status=r.status===302 && res.req.method==='POST' && new URL(res.req.url,origin()).pathname==='/authorize'?303:r.status;
      const responsePath=new URL(res.req.url,origin()).pathname;
      if(['/login/google/callback','/login/authentication/callback'].includes(responsePath)&&!headers.Location){
        const token=o.random();if(cleanPages.size>=64){const oldest=cleanPages.keys().next().value;clearTimeout(cleanPages.get(oldest).timer);cleanPages.delete(oldest);}
        const page={status,headers,body,browserBinding:actorBindings.get(actor)};page.timer=setTimeout(()=>cleanPages.delete(token),60000);page.timer.unref?.();cleanPages.set(token,page);
        res.writeHead(303,{...headers,'Content-Type':'text/plain; charset=utf-8',Location:'/continue?view='+token});res.end();
      }else{res.writeHead(status,headers);res.end(body);}
      // Endpoint actors finish after responding; keep only authorization transactions awaiting browser input.
      const paused=r.status===302&&r.headers.Location?.startsWith(upstreamAuthorization()) || r.body?.view==='authentication_redirect' || r.body?.view==='consent' || r.body?.view==='device_consent' || r.body?.error==='invalid_consent_binding';
      if(!paused)stopActor(actor);
    }
  };
  const respond=(res,status,body)=>{res.writeHead(status,{'Content-Type':'application/json','Cache-Control':'no-store','Pragma':'no-cache'});res.end(JSON.stringify(body))};
  function waitForResponse(requestId,res,actor){
    const target={requestId,res,actor,ready:actor!==undefined};
    target.timer=setTimeout(()=>{if(pending.get(requestId)!==target)return;pending.delete(requestId);target.cancelled=true;stopActor(target.actor);if(!res.writableEnded)respond(res,504,{error:'request_timeout'})},15000);
    pending.set(requestId,target);
    res.once('close',()=>{if(pending.get(requestId)===target){clearTimeout(target.timer);pending.delete(requestId);target.cancelled=true;stopActor(target.actor)}});
    return target;
  }
  async function handle(req,res){
    let responseWaiter;
    try {
      // An issuer with a path (RFC 8414 3.1, OIDC Discovery 4.1): its endpoints and
      // OpenID configuration are under the path, its OAuth metadata at
      // /.well-known/oauth-authorization-server followed by the path, a
      // terminating "/" removed; the routes below see paths without it.
      {const issuerPath=new URL(o.cfg().issuer).pathname.replace(/\/+$/,''),path=new URL(req.url,origin()).pathname;
       if(issuerPath){const rest=req.url.slice(path.length);let routed=null;
        if(path==='/.well-known/oauth-authorization-server'+issuerPath)routed='/.well-known/oauth-authorization-server';
        else if(path.startsWith(issuerPath+'/'))routed=path.slice(issuerPath.length);
        if(routed!==null){req.url=routed+rest;if(res.req)res.req.url=routed+rest;}}}
      const url=new URL(req.url,origin());const c=o.cfg();
      if(req.method==='POST' && url.pathname==='/register'){
        const now=performance.now(),peer=req.socket?.remoteAddress||'unknown';
        let budget=registrationPeers.get(peer);
        if(!budget || now-budget.start>=60000){
          for(const [key,value] of registrationPeers)if(now-value.start>=60000)registrationPeers.delete(key);
          if(registrationPeers.size>=1024&&!registrationPeers.has(peer)){res.setHeader('Retry-After','60');return respond(res,429,{error:'temporarily_unavailable',error_description:'Registration admission limit exceeded'});}
          budget={start:now,count:0};registrationPeers.set(peer,budget);
        }
        budget.count++;
        if(budget.count>o.registrationRequestsPerMinute){res.setHeader('Retry-After',String(Math.max(1,Math.ceil((60000-(now-budget.start))/1000))));return respond(res,429,{error:'temporarily_unavailable',error_description:'Registration request limit exceeded'});}
        if(activeRegistrations>=o.registrationConcurrentLimit){res.setHeader('Retry-After','1');return respond(res,503,{error:'temporarily_unavailable',error_description:'Registration capacity is exhausted'});}
        activeRegistrations++;let released=false;const release=()=>{if(!released){released=true;activeRegistrations--;}};res.once('finish',release);res.once('close',release);
      }

      res.setHeader('Content-Security-Policy',"frame-ancestors 'none'; base-uri 'none'");
      res.setHeader('X-Frame-Options','DENY');
      res.setHeader('Cache-Control','no-store');res.setHeader('Pragma','no-cache');
      const allowedHosts=[new URL(origin()).host,...o.allowedHosts()];
      if(!allowedHosts.includes(req.headers.host))return respond(res,400,{error:'invalid_request'});
      if(!c.features.oidc&&['/.well-known/openid-configuration','/userinfo'].includes(url.pathname))return respond(res,404,{error:'not_found'});
      const cors=['/token','/register','/userinfo','/revoke','/introspect','/jwks'].includes(url.pathname) || url.pathname.startsWith('/.well-known/') || url.pathname.startsWith('/register/');
      if(cors){res.setHeader('Access-Control-Allow-Origin','*');res.setHeader('Access-Control-Allow-Headers','Authorization, Content-Type'+((c.features.optional||[]).some(f=>['dpop-refresh-binding','dpop-access-binding'].includes(f))?', DPoP':'')+((c.features.optional||[]).includes('client-attestation')?', OAuth-Client-Attestation, OAuth-Client-Attestation-PoP':''));res.setHeader('Access-Control-Allow-Methods','GET, POST, OPTIONS');if(req.method==='OPTIONS'){res.writeHead(204);return res.end()}}
      if(url.pathname==='/inspect/runtime.xml') {
        if(!o.inspectorKeyMatches)return respond(res,404,{error:'not_found'});
        const supplied=bearerToken(req.headers.authorization);
        if(!o.inspectorKeyMatches(supplied))return respond(res,401,{error:'unauthorized'});
        const esc=x=>String(x).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
        const actors=await host.inspect();
        res.writeHead(200,{'Content-Type':'application/xml','Cache-Control':'no-store'});return res.end('<i:runtime xmlns:i="urn:corpo:inspection" engine="'+o.actorRuntime+'" profile="'+o.authorizationProfile+'">'+actors.map(a=>'<i:instance session="'+a.session+'" chart="'+esc(a.chart)+'" parent="'+(a.parent || '')+'" state="'+esc(JSON.stringify(a.state))+'">'+a.profiles.map(p=>'<i:applied profile="'+esc(p)+'"/>').join('')+'</i:instance>').join('')+runtimeAudit.map(e=>'<i:policy-application profile="'+esc(e.profile)+'" session="'+esc(e.session)+'" phase="'+esc(e.phase)+'" peer-hash="'+esc(e.peerHash)+'"/>').join('')+'</i:runtime>');
      }
            if(req.headers.origin && req.headers.origin!==new URL(origin()).origin && !cors && !['/authorize','/token','/register','/revoke','/introspect','/userinfo'].includes(url.pathname))return respond(res,403,{error:'invalid_origin'});
      const methods={'/authorize':['GET','POST'],'/token':['POST'],'/register':['POST'],'/revoke':(c.features.optional||[]).includes('revocation-jsonp')?['GET','POST']:['POST'],'/introspect':['POST'],'/userinfo':['GET','POST'],'/consent':['POST'],'/mcp':['POST'],'/jwks':['GET'],'/login/google/callback':['GET'],'/login/authentication/callback':['GET'],'/grants':['GET'],'/grants/revoke':['POST'],'/logout':['POST'],'/cimd':['POST'],'/device_authorization':['POST'],'/device':['GET','POST']};if(methods[url.pathname]&&!methods[url.pathname].includes(req.method)){res.setHeader('Allow',methods[url.pathname].join(', '));return respond(res,405,{error:'method_not_allowed'})}
      if(req.method==='GET'&&url.pathname==='/logged-out'){res.writeHead(200,{'Content-Type':'text/html; charset=utf-8'});return res.end('<!doctype html><title>Signed out</title><h1>Signed out</h1><p>Session-bound browser refresh tokens are no longer usable. Separately approved native or offline access has its stated lifetime.</p><a href="/grants">Manage approvals</a>')}
      const offered=name=>(c.features.optional||[]).includes(name);
      if(req.method==='GET' && url.pathname==='/.well-known/oauth-protected-resource/mcp')return respond(res,200,offered('signed-metadata')?await signedMetadata(resourceMetadata(c),c,adapters):resourceMetadata(c));
      if(req.method==='GET' && ['/.well-known/oauth-authorization-server','/.well-known/openid-configuration'].includes(url.pathname))return respond(res,200,offered('signed-metadata')?await signedMetadata(providerMetadata(c),c,adapters):providerMetadata(c));
      // OIDC Discovery 2: WebFinger issuer discovery (RFC 7033), over TLS only, for
      // an account or a URL of this host, answering this issuer's https URL.
      if(req.method==='GET' && url.pathname==='/.well-known/webfinger' && offered('webfinger') && c.features.oidc){
        const issuerURL=new URL(c.issuer),resource=url.searchParams.getAll('resource'),rels=url.searchParams.getAll('rel');
        if(new URL(origin()).protocol!=='https:'||issuerURL.protocol!=='https:'||!issuerURL.host||issuerURL.search||issuerURL.hash||c.issuer.includes('?')||c.issuer.includes('#'))return respond(res,404,{error:'not_found'});
        if(resource.length!==1)return respond(res,400,{error:'invalid_request'});
        const account=/^acct:([^@\s]+)@([^@\s]+)$/i.exec(resource[0]);let host='';
        if(account)host=account[2].toLowerCase();else{try{const target=new URL(resource[0]);if(target.protocol==='https:')host=target.host.toLowerCase()}catch{}}
        if(host!==issuerURL.host.toLowerCase())return respond(res,404,{error:'not_found'});
        const issuerRel='http://openid.net/specs/connect/1.0/issuer';
        res.writeHead(200,{'Content-Type':'application/jrd+json','Cache-Control':'no-store'});
        return res.end(JSON.stringify({subject:resource[0],links:!rels.length||rels.includes(issuerRel)?[{rel:issuerRel,href:c.issuer}]:[]}));
      }
      // The issuer's documentation, policy and terms (RFC 8414 2, OIDC Discovery 3),
      // and the page that shows a person registering a client where they are.
      if(req.method==='GET' && ['/docs','/policy','/terms','/developers'].includes(url.pathname) && offered('optional-provider-metadata')){
        const french=offered('localized-metadata')&&url.searchParams.get('ui_locales')?.split(' ')[0]?.toLowerCase().startsWith('fr'),h=htmlEscape;
        const pages={
          '/docs':french?['Documentation','<h2 id="registration">Enregistrement</h2><p>Enregistrez un client à '+h(c.issuer)+'/register (RFC 7591).</p><h2 id="resource">Ressource</h2><p>'+h(c.resource)+'</p>']:['Documentation','<h2 id="registration">Registering a client</h2><p>Register a client at '+h(c.issuer)+'/register (RFC 7591). Errors: <span id="invalid_client_metadata">invalid_client_metadata</span>, <span id="invalid_redirect_uri">invalid_redirect_uri</span>, <span id="invalid_software_statement">invalid_software_statement</span>, <span id="unapproved_software_statement">unapproved_software_statement</span>.</p><h2 id="resource">The resource</h2><p>'+h(c.resource)+' accepts bearer access tokens with the scope mcp:read.</p>'],
          '/policy':french?['Politique des données','<p>Les données fournies par ce serveur ne servent qu’à l’utilisateur qui les a autorisées.</p>']:['Data policy','<p>A client may use the data this server provides only for the person who authorized it, and only for the scopes they approved.</p>'],
          '/terms':french?['Conditions d’utilisation','<p>Les clients respectent la politique des données.</p>']:['Terms of service','<p>Clients follow the data policy and keep their credentials secret.</p>'],
          '/developers':french?['Enregistrer un client','<p>Avant d’enregistrer un client, lisez <a id="op-policy" href="'+h(c.issuer)+'/policy">la politique des données</a> et <a id="op-tos" href="'+h(c.issuer)+'/terms">les conditions d’utilisation</a>.</p>']:['Registering a client','<p>Before you register a client at <code>'+h(c.issuer)+'/register</code>, read <a id="op-policy" href="'+h(c.issuer)+'/policy">the data policy</a> and <a id="op-tos" href="'+h(c.issuer)+'/terms">the terms of service</a>, and <a href="'+h(c.issuer)+'/docs">the documentation</a>.</p>']};
        const [title,body]=pages[url.pathname];
        res.writeHead(200,{'Content-Type':'text/html; charset=utf-8','Content-Language':french?'fr':'en'});return res.end('<!doctype html><html lang="'+(french?'fr':'en')+'"><meta charset="utf-8"><title>'+h(title)+'</title><h1>'+h(title)+'</h1>'+body+'</html>');
      }
      // OIDC Core 10.2, 10.2.1 (oidc stream): with encrypted Request Objects the set also
      // publishes the decryption key ("use":"enc"), and a max-age, so clients fetch a
      // rotated set again when it ends.
      if(req.method==='GET' && url.pathname==='/jwks' && c.features.optional?.includes('request-object-encryption') && adapters.encryptionJWKS){const keys=[...adapters.signingKeys.jwks(),...(offered('es256-signing')&&adapters.signingKeys.ecJWKS?adapters.signingKeys.ecJWKS():[]),...await adapters.encryptionJWKS()];res.writeHead(200,{'Content-Type':'application/json','Cache-Control':'public, max-age=300'});return res.end(JSON.stringify({keys}))}
      if(req.method==='GET' && url.pathname==='/jwks')return respond(res,200,{keys:[...adapters.signingKeys.jwks(),...(offered('es256-signing')&&adapters.signingKeys.ecJWKS?adapters.signingKeys.ecJWKS():[])]});
      if(o.fixtureGoogle && req.method==='GET' && url.pathname==='/__mock/google') {
        const code=adapters.issueGoogleCode(url.searchParams.get('nonce'),{},url.searchParams.get('code_challenge'),{authorization:url});const callback=new URL(c.googleCallback);callback.searchParams.set('code',code);callback.searchParams.set('state',url.searchParams.get('state'));res.writeHead(302,{Location:callback.href});return res.end();
      }
      const chunks=[];let size=0;for await(const chunk of req){size+=chunk.length;if(size>65536)return respond(res,413,{error:'invalid_request'});chunks.push(chunk)}
      const body=new TextDecoder('utf8',{fatal:true}).decode(concatenate(chunks));
      const contentType=req.headers['content-type']?.split(';')[0].trim().toLowerCase();
      if(req.method==='POST' && ['/register','/cimd'].includes(url.pathname) && contentType!=='application/json')return respond(res,415,{error:'invalid_request'});
      if(req.method==='POST' && (['/token','/revoke','/introspect','/consent','/authorize','/grants/revoke','/logout','/device_authorization','/device'].includes(url.pathname) || url.pathname==='/userinfo'&&body) && contentType!=='application/x-www-form-urlencoded')return respond(res,415,{error:'invalid_request'});
      const data=body?(contentType==='application/json'?strictJSON(body):formParameters(body,url.pathname)):{};
      if(!data || typeof data!=='object' || Array.isArray(data))return respond(res,400,{error:'invalid_request'});
      if(['/mcp','/userinfo'].includes(url.pathname)){
        const queryTokens=url.searchParams.getAll('access_token');
        const formToken=contentType==='application/x-www-form-urlencoded' && new URLSearchParams(body).has('access_token');
        const tokenMethods=Number(queryTokens.length>0)+Number(formToken)+Number(req.headers.authorization!==undefined);
        if(queryTokens.length>1 || tokenMethods>1)return respond(res,400,{error:'invalid_request'});
      }
      const cookieName=origin().startsWith('https:')?'__Host-corpo_browser':'corpo_browser';
      const cookie=(req.headers.cookie || '').split(';').map(s=>s.trim()).find(s=>s.startsWith(cookieName+'='))?.slice(cookieName.length+1);
      const browserBinding=cookie || o.random();
      if(!cookie)res.setHeader('Set-Cookie',`${cookieName}=${browserBinding}; HttpOnly; SameSite=Lax; Path=/${origin().startsWith('https:')?'; Secure':''}`);
      if(req.method==='GET'&&url.pathname==='/continue'){const token=url.searchParams.get('view'),page=cleanPages.get(token);if(!page)return respond(res,410,{error:'expired_interaction'});if(page.browserBinding!==browserBinding)return respond(res,403,{error:'invalid_browser_binding'});clearTimeout(page.timer);cleanPages.delete(token);res.writeHead(page.status,page.headers);return res.end(page.body);}
      const requestId=o.random();let actor;
      if(req.method==='GET' && ['/login/google/callback','/login/authentication/callback'].includes(url.pathname)) {
        const p=formParameters(url.search.slice(1),'/login/google/callback');actor=states.get(p.state);if(!actor)return respond(res,400,{error:'unknown_or_expired_state'});
        if(actorBindings.get(actor)!==browserBinding)return respond(res,400,{error:'invalid_browser_binding'});
        states.delete(p.state);responseWaiter=waitForResponse(requestId,res,actor);await host.send(actor,url.pathname==='/login/google/callback'?'google.callback':'authentication.callback',{...p,requestId,browserBinding});
      } else if(req.method==='POST' && url.pathname==='/consent') {
        actor=flows.get(data.flow);if(!actor)return respond(res,400,{error:'unknown_or_expired_flow'});
        responseWaiter=waitForResponse(requestId,res,actor);await host.send(actor,'consent.submit',{requestId,csrf:data.csrf,approve:data.approve==='yes',browserBinding});
      } else {
        let chart, input={...data,requestId,browserBinding};
        if(req.method==='POST' && url.pathname==='/register'){chart='register';input.initialAccessToken=req.headers.authorization!==undefined?bearerToken(req.headers.authorization):undefined}
        // OIDC Registration 4: the client configuration endpoint, read with the registration access token.
        else if(req.method==='GET' && /^\/register\/[^/]+$/.test(url.pathname)){let clientId;try{clientId=decodeURIComponent(url.pathname.slice('/register/'.length))}catch{clientId=''}chart='client-configuration';input={requestId,client_id:clientId,bearer:bearerToken(req.headers.authorization)}}
        // This issuer's CIMD Service: provision a development client identifier URL, and serve its document.
        else if(req.method==='POST' && url.pathname==='/cimd'){chart='cimd-service';input={requestId,operation:'provision',metadata:data}}
        else if(req.method==='GET' && /^\/logos\/[A-Za-z0-9_-]+$/.test(url.pathname)){chart='logo';input={requestId,operation:'serve',key:url.pathname.slice('/logos/'.length)}}
        else if(req.method==='GET' && /^\/cimd\/[^/]+$/.test(url.pathname)){chart='cimd-service';input={requestId,operation:'serve',id:url.pathname.slice('/cimd/'.length)}}
        else if(req.method==='GET'&&url.pathname==='/grants'){chart='grant-management';input={requestId,browserBinding,operation:'list',cursor:url.searchParams.get('cursor')||'',flow:o.random()}}
        else if(req.method==='POST'&&url.pathname==='/grants/revoke'){chart='grant-management';input={requestId,browserBinding,operation:'revoke',family:data.family,csrf:data.csrf,flow:o.random()}}
        else if(req.method==='POST'&&url.pathname==='/logout'){chart='grant-management';input={requestId,browserBinding,operation:'logout',csrf:data.csrf,flow:o.random()}}
        else if(['GET','POST'].includes(req.method) && url.pathname==='/authorize'){chart='authorize';input={...(req.method==='GET'?formParameters(url.search.slice(1),'/authorize'):data),requestId,browserBinding,flow:o.random()}}
        // RFC 7009 2.3: JSONP revocation for legacy user agents, when the profile offers it.
        else if(req.method==='GET' && url.pathname==='/revoke'){const query=formParameters(url.search.slice(1),'/revoke');chart='revoke';input={...query,...credentials(req.headers.authorization,query),requestId,browserBinding,jsonp:true}}
        // RFC 8628: the device grant's endpoints, where the profile offers it (final-flows stream).
        else if(req.method==='POST' && url.pathname==='/device_authorization' && offered('device-authorization-grant')){chart='device-authorization';input={...data,...credentials(req.headers.authorization,data),requestId};if(offered('client-attestation')){if(req.headers['oauth-client-attestation']!==undefined)input.clientAttestation=attestationHeader(req,'oauth-client-attestation');if(req.headers['oauth-client-attestation-pop']!==undefined)input.clientAttestationPoP=attestationHeader(req,'oauth-client-attestation-pop')}}
        else if(['GET','POST'].includes(req.method) && url.pathname==='/device' && offered('device-authorization-grant')){chart='device-verification';input={user_code:(req.method==='GET'?formParameters(url.search.slice(1),'/device'):data).user_code,requestId,browserBinding,flow:o.random()}}
        else if(req.method==='POST' && ['/token','/revoke','/introspect'].includes(url.pathname)){chart=url.pathname.slice(1);input={...data,...credentials(req.headers.authorization,data),requestId,browserBinding};if(url.pathname==='/token')input.dpop=dpopHeader(req);
          // RFC 8705 2: the certificate of the mutual-TLS connection; the attestation headers of draft-ietf-oauth-attestation-based-client-auth.
          if(offered('mtls-client-auth')){const certificate=o.clientCertificate?.(req);if(certificate)input.clientCertificate=certificate}
          if(offered('client-attestation')){if(req.headers['oauth-client-attestation']!==undefined)input.clientAttestation=attestationHeader(req,'oauth-client-attestation');if(req.headers['oauth-client-attestation-pop']!==undefined)input.clientAttestationPoP=attestationHeader(req,'oauth-client-attestation-pop')}}
        // The challenge endpoint of draft-ietf-oauth-attestation-based-client-auth-12 (section 7.3).
        else if(req.method==='POST' && url.pathname==='/challenge' && offered('client-attestation')){chart='attestation-challenge';input={requestId}}
        else if(['GET','POST'].includes(req.method) && url.pathname==='/userinfo'){
          if(data.access_token!==undefined && (req.method!=='POST'||req.headers.authorization!==undefined))return respond(res,400,{error:'invalid_request'});
          chart='userinfo';input={requestId,bearer:data.access_token??(bearerToken(req.headers.authorization))};
        }
        // A Claims Provider's endpoint (OIDC Core 5.6.2; oidc stream): its Claims as a JWT, for its access token.
        else if(req.method==='GET' && url.pathname==='/claims' && c.features.optional?.includes('aggregated-claims')){chart='claims-source';input={requestId,bearer:bearerToken(req.headers.authorization)}}
        else if(req.method==='POST' && url.pathname==='/mcp'){chart='resource';input={requestId,bearer:bearerToken(req.headers.authorization),rpcId:data.id,method:data.method,params:data.params || {}};
          // RFC 9449 7.1: a DPoP-bound access token comes with the DPoP scheme and a proof; RFC 8705 3.2: a certificate-bound one over the same certificate.
          const dpopScheme=offered('dpop-access-binding')&&typeof req.headers.authorization==='string'?/^DPoP +([A-Za-z0-9._~+/-]+=*)$/i.exec(req.headers.authorization):null;
          if(dpopScheme)Object.assign(input,{bearer:dpopScheme[1],scheme:'DPoP',...(dpopHeader(req)!==undefined?{dpop:dpopHeader(req)}:{})});
          if(offered('mtls-client-auth')){const certificate=o.clientCertificate?.(req);if(certificate)input.clientCertificate=certificate}
          // draft-ietf-oauth-attestation-based-client-auth-12: a Client Attestation at the resource.
          if(offered('resource-client-attestation')){if(req.headers['oauth-client-attestation']!==undefined)input.clientAttestation=attestationHeader(req,'oauth-client-attestation');if(req.headers['oauth-client-attestation-pop']!==undefined)input.clientAttestationPoP=attestationHeader(req,'oauth-client-attestation-pop')}}
        else return respond(res,404,{error:'not_found'});
        responseWaiter=waitForResponse(requestId,res);
        actor=await host.spawn(chart,{cfg:c,req:input});
        if(pending.get(requestId)===responseWaiter&&!res.destroyed&&!res.writableEnded){
          if(chart==='authorize'||chart==='grant-management'||chart==='device-verification')flows.set(input.flow,actor);
          actorBindings.set(actor,browserBinding);
          responseWaiter.actor=actor;responseWaiter.ready=true;
          if(responseWaiter.earlyResponse)hooks.onResponse(responseWaiter.earlyResponse);
        }else stopActor(actor);
      }
      await host.idle();
    } catch(error){if(responseWaiter&&pending.get(responseWaiter.requestId)===responseWaiter){clearTimeout(responseWaiter.timer);pending.delete(responseWaiter.requestId);stopActor(responseWaiter.actor)}if(!res.headersSent&&!res.destroyed)respond(res,400,{error:'invalid_request'});else if(!res.destroyed)res.end();if(!closing)o.log(error.message)}
  }
  let closePromise;
  return {hooks,handle,
    attach(parts){host=parts.host;adapters=parts.adapters},
    get host(){return host},
    close(){return closePromise??=(async()=>{closing=true;for(const p of pending.values()){clearTimeout(p.timer);p.res.destroy?.();stopActor(p.actor)}pending.clear();flows.clear();states.clear();actorBindings.clear();for(const page of cleanPages.values())clearTimeout(page.timer);cleanPages.clear();await Promise.all([...stopping]);})()}};
}
