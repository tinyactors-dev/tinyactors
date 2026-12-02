/* Pure chart code. No I/O, wall clock, entropy or transport access. */
function words(value) { return typeof value === 'string' ? value.split(' ').filter(Boolean) : []; }
function has(scope, value) { return words(scope).indexOf(value) >= 0; }
function subset(a, b) { return words(a).every(function(s) { return has(b, s); }); }
function fail(error, description) { return {error:error, error_description:description}; }
function ipv6(value) {
  if(!value || value.indexOf('%')>=0)return false;
  if(value.indexOf('.')>=0){var last=value.lastIndexOf(':');if(last<0)return false;var octets=value.slice(last+1).split('.');if(octets.length!==4 || octets.some(function(o){return !/^(0|[1-9][0-9]{0,2})$/.test(o) || Number(o)>255;}))return false;value=value.slice(0,last)+':0:0';}
  var split=value.split('::');if(split.length>2)return false;
  var a=split[0]?split[0].split(':'):[],b=split.length===2 && split[1]?split[1].split(':'):[];
  if(a.concat(b).some(function(p){return !/^[0-9A-Fa-f]{1,4}$/.test(p);}))return false;
  return split.length===2?a.length+b.length<8:a.length===8;
}
function authorityValid(authority) {
  var m=/^(\[[^\]]+\]|[A-Za-z0-9](?:[A-Za-z0-9.-]*[A-Za-z0-9])?)(?::([0-9]{1,5}))?$/.exec(authority);
  if(!m || m[2]!==undefined && Number(m[2])>65535 || /\.\./.test(m[1]))return false;
  return m[1][0]!=='[' || ipv6(m[1].slice(1,-1));
}
function uri(value) {
  if(typeof value !== 'string' || /[^A-Za-z0-9\-._~:/?#\[\]@!$&'()*+,;=%]/.test(value) || /%(?![0-9a-fA-F]{2})/.test(value))return null;
  var m=/^([A-Za-z][A-Za-z0-9+.-]*):(?:\/\/([^/?#]*))?([^?#]*)(?:\?([^#]*))?(?:#(.*))?$/.exec(value);
  if(!m || m[2] && m[2].indexOf('@')>=0 || /[\[\]]/.test(m[3]) || m[4]!==undefined && /[\[\]]/.test(m[4]))return null;
  var scheme=m[1].toLowerCase(),authority=m[2] || '',host=authority.replace(/:[0-9]+$/,'').toLowerCase();
  if((scheme==='http'||scheme==='https')&&!authorityValid(authority))return null;
  return {scheme:scheme,authority:authority,host:host,path:m[3],query:m[4],fragment:m[5]};
}
function redirectValid(value, kind, profile, implicit) {
  var u=uri(value);if(!u || u.fragment!==undefined || /[ *]/.test(u.authority)) return false;
  if(u.query!==undefined){try{if(u.query.split('&').some(function(p){return ['code','state','iss','error','error_description','error_uri'].indexOf(decodeURIComponent(p.split('=')[0].replace(/\+/g,' ')))>=0;}))return false;}catch(e){return false;}}
  if(profile==='oidc-dynamic' && kind==='web' && implicit && (u.scheme!=='https' || u.host==='localhost'))return false;
  if(profile==='oidc-dynamic' && kind==='native' && u.scheme==='https')return false;
  if(u.scheme==='https')return authorityValid(u.authority);
  if(u.scheme==='http') return kind==='native' && (u.host==='localhost' || u.host==='127.0.0.1' || u.host==='[::1]');
  return kind==='native' && u.scheme.indexOf('.')>0 && !u.authority;
}
function mcpRedirectValid(value) {
  var u=uri(value);return !!u && (u.scheme==='https' || u.scheme==='http' && ['localhost','127.0.0.1','[::1]'].indexOf(u.host)>=0);
}
function redirectMatches(actual, registered, kind) {
  if(actual===registered) return true;
  var a=uri(actual), b=uri(registered);
  if(kind!=='native' || !a || !b || a.scheme!=='http' || b.scheme!=='http' || ['localhost','127.0.0.1','[::1]'].indexOf(a.host)<0 || a.fragment!==undefined || b.fragment!==undefined)return false;
  // Preserve every original byte except the authority's decimal port suffix.
  // uri() normalizes scheme/host for validation, never for redirect matching.
  function withoutPort(value, parsed) {var start=value.indexOf('://')+3;return value.slice(0,start)+parsed.authority.replace(/:[0-9]+$/,'')+value.slice(start+parsed.authority.length);}
  return withoutPort(actual,a)===withoutPort(registered,b);
}
function responseType(value){if(typeof value!=='string')return null;var parts=words(value);if(!parts.length || parts.some(function(p,i){return parts.indexOf(p)!==i;}))return null;return parts.sort().join(' ');}
// An embedded JWK Set of public RSA keys (RFC 7517 5, RFC 7518 6.3.1): no
// private or symmetric members, canonical base64url integers, unique kids, and
// use and key_ops that agree.
function publicJWKS(jwks,cfg) {
  var ecAllowed=['id-token-encryption','userinfo-encryption','es256-signing'].some(function(f){return offers(cfg,f);});
  var keyIds=[];
  function integerEncoding(value) {
    if(typeof value!=='string' || !/^[A-Za-z0-9_-]+$/.test(value) || value.length%4===1 || value.length<2)return false;
    var alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_',last=alphabet.indexOf(value[value.length-1]);
    return (alphabet.indexOf(value[0])<<2 | alphabet.indexOf(value[1])>>4)!==0 && (value.length%4!==2 || (last&15)===0) && (value.length%4!==3 || (last&3)===0);
  }
  if(!jwks || typeof jwks!=='object' || Array.isArray(jwks) || !Array.isArray(jwks.keys))return false;
  return !jwks.keys.some(function(k){
    // OIDC Core 10.2 (ECDH-ES): a P-256 public key on the curve, for encryption only;
    // with es256-signing (RFC 7518 3.4) also for ES256 signatures.
    if(ecAllowed && k && typeof k==='object' && !Array.isArray(k) && k.kty==='EC')return !p256PublicPoint(k) || ['d','k'].some(function(name){return k[name]!==undefined;}) || k.use!==undefined && k.use!=='enc' && !(k.use==='sig' && offers(cfg,'es256-signing')) || k.kid!==undefined && (typeof k.kid!=='string' || !k.kid || keyIds.indexOf(k.kid)>=0) || (k.kid!==undefined && !keyIds.push(k.kid));
    if(!k || typeof k!=='object' || Array.isArray(k) || k.kty!=='RSA' || !integerEncoding(k.n) || !integerEncoding(k.e) || ['d','p','q','dp','dq','qi','oth','k'].some(function(name){return k[name]!==undefined;}))return true;
    if(k.kid!==undefined && (typeof k.kid!=='string' || !k.kid || keyIds.indexOf(k.kid)>=0))return true;
    if(k.kid!==undefined)keyIds.push(k.kid);
    if(k.use!==undefined && ['sig','enc'].indexOf(k.use)<0 || k.alg!==undefined && typeof k.alg!=='string')return true;
    if(k.key_ops!==undefined && (!Array.isArray(k.key_ops) || k.key_ops.some(function(op,i){return typeof op!=='string' || !op || k.key_ops.indexOf(op)!==i;}) || k.use==='sig' && k.key_ops.some(function(op){return ['sign','verify'].indexOf(op)<0;}) || k.use==='enc' && k.key_ops.some(function(op){return ['encrypt','decrypt','wrapKey','unwrapKey','deriveKey','deriveBits'].indexOf(op)<0;})))return true;
    return false;
  });
}
function safeClient(c) {var out=Object.assign(Object.create(null),c);delete out.client_secret_hash;delete out.registration_access_token_hash;delete out.client_secret_key;delete out.configuration_read;return out;}
function clientAuth(req,c) {
  if(!c) return false;
  if(c.token_endpoint_auth_method==='none') return !req.authMethod && req.client_secret===undefined;
  return req.authMethod===c.token_endpoint_auth_method && typeof req.client_secret==='string' && req.client_secret.length>0;
}
// The claims request parameter as an object (OIDC Core 5.5), or null when it
// is not a JSON object.
function claimsObject(text) {
  try{var claims=JSON.parse(text);return claims && typeof claims==='object' && !Array.isArray(claims)?claims:null;}catch(e){return null;}
}
function authorizationLocation(req,cfg,values) {
  var pairs=Object.keys(values).filter(function(k){return values[k]!==undefined}).map(function(k){return encodeURIComponent(k)+'='+encodeURIComponent(values[k])});
  if(req.state!==undefined)pairs.push('state='+encodeURIComponent(req.state));pairs.push('iss='+encodeURIComponent(cfg.issuer));
  var fragment=cfg.features.implicit && (req.response_mode==='fragment' || req.response_mode!=='form_post' && (['id_token','id_token token'].indexOf(req.response_type)>=0 || ['code id_token','code token','code id_token token'].indexOf(req.response_type)>=0 && cfg.features.responseTypes.indexOf(req.response_type)>=0));
  // RFC 9700 4.11.2: an empty fragment stops a browser reattaching the fragment of
  // the request URL to a query-mode redirect (fragment-reattachment-guard).
  return req.redirect_uri+(fragment?'#':req.redirect_uri.indexOf('?')<0?'?':'&')+pairs.join('&')+(!fragment && offers(cfg,'fragment-reattachment-guard')?'#_':'');
}
function authorizationResponse(req,cfg,values) {
  var fields=Object.assign({},values,{iss:cfg.issuer});if(req.state!==undefined)fields.state=req.state;
  // RFC 9700 4.16 (web-message): posted only to the origin of the redirect URI,
  // which was matched exactly against the registered ones; never to "*".
  if(req.response_mode==='web_message' && offers(cfg,'web-message') && webMessageOrigin(req.redirect_uri))return {requestId:req.requestId,status:200,headers:{'Cache-Control':'no-store'},body:{view:'web_message',targetOrigin:webMessageOrigin(req.redirect_uri),fields:fields}};
  return req.response_mode==='form_post'?{requestId:req.requestId,status:200,headers:{'Cache-Control':'no-store'},body:{view:'form_post',action:req.redirect_uri,fields:fields}}:{requestId:req.requestId,status:302,headers:{'Cache-Control':'no-store',Location:authorizationLocation(req,cfg,values)},body:''};
}
function accessClaimsShape(d,cfg) {
  if(!d.valid || !d.claims || typeof d.claims!=='object' || Array.isArray(d.claims) || !d.header || typeof d.header.typ!=='string' || ['at+jwt','application/at+jwt'].indexOf(d.header.typ.toLowerCase())<0)return false;var c=d.claims;
  return c.iss===cfg.issuer && (c.aud===cfg.resource || Array.isArray(c.aud) && c.aud.length>0 && c.aud.every(function(a){return typeof a==='string';}) && c.aud.indexOf(cfg.resource)>=0) && typeof c.sub==='string' && c.sub.length>0 && typeof c.client_id==='string' && c.client_id.length>0 && typeof c.jti==='string' && c.jti.length>0 && typeof c.exp==='number' && isFinite(c.exp) && typeof c.iat==='number' && isFinite(c.iat) && (c.nbf===undefined || typeof c.nbf==='number' && isFinite(c.nbf)) && typeof c.scope==='string';
}
function accessClaimsTime(claims,now) {
  return claims.exp>now && claims.iat<=now+60 && (claims.nbf===undefined || claims.nbf<=now);
}
function accessClaims(d,cfg) {
  return accessClaimsShape(d,cfg) && accessClaimsTime(d.claims,cfg.now);
}

function authenticationIdentity(identity,cfg,now) {
  var issuer=cfg.authenticationIssuer || cfg.issuer,u=identity && uri(identity.issuer);
  return !!identity && identity.ok===true && identity.issuer===issuer && !!u && u.scheme==='https' && u.query===undefined && u.fragment===undefined && typeof identity.subject==='string' && /^[\x00-\x7f]{1,255}$/.test(identity.subject) && typeof identity.auth_time==='number' && isFinite(identity.auth_time) && identity.auth_time<=now;
}
function authenticationFresh(identity,req,startedAt,now) {
  if(has(req.prompt,'login') || req.max_age!==undefined && Number(req.max_age)===0)return identity.reauthenticated===true && identity.auth_time>=startedAt;
  return req.max_age===undefined || now-identity.auth_time<=Number(req.max_age);
}
function authenticationError(identity) {
  return identity && ['access_denied','login_required','interaction_required','account_selection_required','consent_required','temporarily_unavailable','server_error'].indexOf(identity.error)>=0?identity.error:'access_denied';
}
function consentReuseAllowed(req,client,cfg) {
  if(Array.isArray(cfg.trustedClientIds) && cfg.trustedClientIds.indexOf(client.client_id)>=0)return true;
  // The shipped unverified-client ceiling is read-only MCP plus a subject
  // identifier. HTTPS redirect possession is the recipient binding, not a
  // verified-publisher assertion. Native and long-lived grants need new consent.
  // OAuth 2.1 7.3.3 (claimed-https-identity): a native app whose redirects are all
  // claimed https URLs, which the platform delivers only to the app that owns the
  // domain, may be accepted as identified like a web client.
  var nativeIdentified=client.application_type==='native' && offers(cfg,'claimed-https-identity');
  return !has(req.scope,'offline_access') && subset(req.scope,'openid mcp:read') && (client.application_type!=='native' || nativeIdentified) && client.redirect_uris.every(function(value){var u=uri(value);return !!u && u.scheme==='https';});
}
function browserSessionBound(scope,client) {
  return client.application_type!=='native' && !has(scope,'offline_access');
}

function matchingCompatibility(cfg,role,peer,phase) {
 return (cfg.compatibilityProfiles || []).filter(function(p){return p.enabled===true && p.role===role && p.selector===peer && p.phase===phase && Date.parse(p.expires+'T00:00:00Z')>cfg.now*1000;});
}
function applyCompatibility(request,profile) {
 var output=Object.assign({},request);
 if(profile.behavior==='scope-filter' && typeof output.scope==='string') {
  var removed=words(profile.remove);
  if(removed.indexOf('openid')>=0 || removed.indexOf('mcp:read')>=0)throw Error('Compatibility cannot remove mandatory identity/resource scopes');
  output.scope=words(output.scope).filter(function(scope){return removed.indexOf(scope)<0;}).join(' ');
 }
 if(profile.behavior==='require-token-redirect-uri')output.compatibilityRequireRedirect=true;
 // A legacy client keeps the OpenID Connect Core 9 client assertion audiences (compatibility.xml).
 if(profile.behavior==='legacy-assertion-audience')output.compatibilityAssertionAudience=true;
 return output;
}
function requestObjectClaims(claims,req,client,cfg) {
 var strict=jarStrict(cfg,client,req);
 if(!claims || typeof claims!=='object' || Array.isArray(claims) || claims.request!==undefined || claims.request_uri!==undefined || typeof req.client_id!=='string' || !req.client_id)return false;
 // RFC 9101 5: only client_id need accompany a Request Object; OIDC Core 6.1
 // still asks an OpenID request for response_type and scope (with openid) outside.
 if(!strict && (!has(req.scope,'openid') || !responseType(req.response_type)) || strict && !responseType(claims.response_type))return false;
 var strings=['client_id','response_type','response_mode','redirect_uri','scope','state','nonce','prompt','display','ui_locales','claims_locales','login_hint','id_token_hint','acr_values','code_challenge','code_challenge_method'];
 if(strings.some(function(name){return claims[name]!==undefined && typeof claims[name]!=='string';}))return false;
 if(claims.max_age!==undefined && !(typeof claims.max_age==='string' || typeof claims.max_age==='number' && isFinite(claims.max_age)))return false;
 if(claims.claims!==undefined && !(typeof claims.claims==='string' || claims.claims && typeof claims.claims==='object' && !Array.isArray(claims.claims)))return false;
 if(claims.client_id!==undefined && claims.client_id!==req.client_id || !strict && claims.response_type!==undefined && responseType(claims.response_type)!==responseType(req.response_type))return false;
 if(!strict && claims.scope!==undefined && !has(claims.scope,'openid'))return false;
 if(claims.iss!==undefined && claims.iss!==client.client_id)return false;
 if(claims.aud!==undefined){var audiences=Array.isArray(claims.aud)?claims.aud:[claims.aud];if(!audiences.length || audiences.some(function(a){return typeof a!=='string' || !a;}) || audiences.indexOf(cfg.issuer)<0)return false;}
 if(claims.exp!==undefined && (typeof claims.exp!=='number'||!isFinite(claims.exp)||claims.exp<=cfg.now) || claims.nbf!==undefined && (typeof claims.nbf!=='number'||!isFinite(claims.nbf)||claims.nbf>cfg.now) || claims.iat!==undefined && (typeof claims.iat!=='number'||!isFinite(claims.iat)||claims.iat>cfg.now+60))return false;
 return true;
}
function assembleRequest(req,claims,strict) {
 var out=Object.assign({},req),names=['client_id','response_type','response_mode','redirect_uri','scope','resource','state','nonce','prompt','max_age','display','ui_locales','claims_locales','login_hint','id_token_hint','acr_values','claims','registration','code_challenge','code_challenge_method'];
 // RFC 9101 5 and 6.3: a request under RFC 9101's rules uses only the Request
 // Object's parameters, whatever the query repeats (the query's client_id was
 // checked to be the object's); OIDC Core 6.3.3 lets the query fill in others.
 if(strict)names.concat(['dpop_jkt']).forEach(function(name){if(name!=='client_id')delete out[name];});
 names.forEach(function(name){if(claims[name]!==undefined)out[name]=name==='claims' && typeof claims[name]==='object'?JSON.stringify(claims[name]):claims[name];});
 if(strict && typeof claims.dpop_jkt==='string')out.dpop_jkt=claims.dpop_jkt;
 delete out.request;delete out.request_uri;return out;
}
function requestObjectKey(keys,header) {
 if(!Array.isArray(keys))return null;var found=keys.filter(function(k){return k && k.kty==='RSA' && typeof k.n==='string' && typeof k.e==='string' && ['d','p','q','dp','dq','qi','oth','k'].every(function(name){return k[name]===undefined;}) && (k.alg===undefined||k.alg==='RS256') && (k.use===undefined||k.use==='sig') && (k.key_ops===undefined||Array.isArray(k.key_ops)&&k.key_ops.indexOf('verify')>=0&&k.key_ops.every(function(operation,index,all){return typeof operation==='string'&&all.indexOf(operation)===index;})) && (header.kid===undefined||k.kid===header.kid);});return found.length===1?found[0]:null;
}
function validCallback(req,client) {return typeof req.redirect_uri==='string' && client.redirect_uris.some(function(value){return redirectMatches(req.redirect_uri,value,client.application_type);});}
// Whether the issuer's profile offers an optional feature (authorization-profiles.xml,
// <p:feature>). Every optional behaviour asks this, so a profile that does not list
// a feature behaves as if the feature did not exist.
function offers(cfg,feature) {
  return !!cfg && !!cfg.features && Array.isArray(cfg.features.optional) && cfg.features.optional.indexOf(feature)>=0;
}

// ---- Optional registration features (offers(cfg, ...) gates each) ----
// A BCP 47 language tag (RFC 5646 2.1): language, script, region, variants,
// extensions and private use. Tags compare case-insensitively (RFC 5646 2.1.1).
function languageTag(tag) {
  return typeof tag==='string' && tag.length<=64 && /^(?:(?:[A-Za-z]{2,3}(?:-[A-Za-z]{3}){0,3}|[A-Za-z]{4,8})(?:-[A-Za-z]{4})?(?:-(?:[A-Za-z]{2}|[0-9]{3}))?(?:-(?:[A-Za-z0-9]{5,8}|[0-9][A-Za-z0-9]{3}))*(?:-[0-9A-WY-Za-wy-z](?:-[A-Za-z0-9]{2,8})+)*(?:-[Xx](?:-[A-Za-z0-9]{1,8})+)?|[Xx](?:-[A-Za-z0-9]{1,8})+)$/.test(tag);
}
// The human-readable client metadata that may carry a language tag (RFC 7591 2.2,
// OIDC Registration 2.1), and the protected resource's (RFC 9728 2.1).
function localizedClientMetadata(){return ['client_name','client_uri','logo_uri','tos_uri','policy_uri'];}
// The base name of a member "name#tag", or null when it is not a tagged member of names.
function localizedMember(member,names) {
  var at=typeof member==='string'?member.indexOf('#'):-1;
  return at>0 && names.indexOf(member.slice(0,at))>=0 && languageTag(member.slice(at+1))?member.slice(0,at):null;
}
// The value of name for the first of the space-separated locales that has one:
// an exact tag, compared case-insensitively, then the tag cut down subtag by
// subtag (fr-CA finds fr); without a match, the untagged value, used as is.
function localizedValue(object,name,locales) {
  if(!object || typeof object!=='object')return undefined;
  var tagged=Object.keys(object).filter(function(key){return key.indexOf(name+'#')===0;});
  var wanted=words(locales);
  for(var i=0;i<wanted.length;i++){
    var tag=wanted[i].toLowerCase();
    while(tag){
      var found=tagged.filter(function(key){return key.slice(name.length+1).toLowerCase()===tag;});
      if(found.length)return object[found[0]];
      var cut=tag.lastIndexOf('-');tag=cut>0?tag.slice(0,cut):'';
    }
  }
  return object[name];
}
// The JOSE algorithms this issuer offers for each optional cryptographic
// feature; discovery (gateway.mjs) advertises the same lists.
// With client-secret-jose, ID tokens may also be MAC-signed (HS256) and ID tokens
// and UserInfo encrypted with "dir", both keyed by the client_secret (OIDC Core
// 10.1 and 10.2). Request Objects are decrypted with the provider's RSA key only.
// With es256-signing (RFC 7518 3.4, RFC 8725 3.4), private_key_jwt assertions
// may be ES256 and a client may ask for ES256 ID tokens.
function joseOffered(cfg){var secret=offers(cfg,'client-secret-jose'),ec=offers(cfg,'es256-signing');return {clientAssertion:['RS256','HS256'].concat(ec?['ES256']:[]),privateKey:['RS256'].concat(ec?['ES256']:[]),clientSecret:['HS256'],userinfoSigning:['RS256'],idTokenSigning:(secret?['RS256','HS256']:['RS256']).concat(ec?['ES256']:[]),keyManagement:['RSA-OAEP-256','ECDH-ES'].concat(secret?['dir']:[]),requestObjectKeyManagement:['RSA-OAEP-256'],contentEncryption:['A128CBC-HS256','A256CBC-HS512','A128GCM','A256GCM']};}
// Client metadata members an optional feature adds to what the issuer understands.
function optionalClientMetadata(name,cfg) {
  if(offers(cfg,'localized-metadata') && localizedMember(name,localizedClientMetadata()))return true;
  if(offers(cfg,'software-statements') && ['software_id','software_version'].indexOf(name)>=0)return true;
  if(offers(cfg,'third-party-login') && name==='initiate_login_uri')return true;
  if(offers(cfg,'jwt-client-authentication') && name==='token_endpoint_auth_signing_alg')return true;
  if(offers(cfg,'request-object-encryption') && ['request_object_encryption_alg','request_object_encryption_enc'].indexOf(name)>=0)return true;
  if(offers(cfg,'mtls-client-auth') && ['tls_client_auth_subject_dn','tls_client_auth_san_dns'].indexOf(name)>=0)return true;
  return false;
}
// The token endpoint authentication methods a client may register; a client ID
// metadata document client holds no shared secret (CIMD 4).
function clientAuthenticationMethods(cfg,urlClient) {
  var methods=urlClient?['none']:['none','client_secret_basic','client_secret_post'];
  if(offers(cfg,'jwt-client-authentication'))methods=methods.concat(urlClient?['private_key_jwt']:['private_key_jwt','client_secret_jwt']);
  if(offers(cfg,'mtls-client-auth') && !urlClient)methods=methods.concat(['tls_client_auth']);
  // draft-ietf-oauth-attestation-based-client-auth-12 11: an attested client
  // instance authenticates with its Client Attestation (combined with DPoP where
  // the profile offers DPoP).
  if(offers(cfg,'client-attestation'))methods=methods.concat(['attest_jwt_client_auth'],offers(cfg,'dpop-access-binding') || offers(cfg,'dpop-refresh-binding')?['attest_jwt_client_auth_dpop']:[]);
  return methods;
}
// An encryption preference pair (OIDC Registration 2): the alg offered, the enc
// offered or omitted, and no enc without its alg.
function encryptionPreference(alg,enc,algorithms) {
  if(alg===undefined)return enc===undefined;
  return (algorithms || joseOffered().keyManagement).indexOf(alg)>=0 && (enc===undefined || joseOffered().contentEncryption.indexOf(enc)>=0);
}
// Whether a client's registration needs the server to keep its secret as a key:
// client_secret_jwt assertions, HS256 ID tokens and "dir" encryption.
function keepsSecretKey(c) {
  return !!c && (c.token_endpoint_auth_method==='client_secret_jwt' || c.id_token_signed_response_alg==='HS256' || c.id_token_encrypted_response_alg==='dir' || c.userinfo_encrypted_response_alg==='dir');
}
// The number of a P-256 public key coordinate (base64url, 32 octets), or null.
function p256Coordinate(value) {
  if(typeof value!=='string' || !/^[A-Za-z0-9_-]{43}$/.test(value))return null;
  var alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_',n=BigInt(0),bits=0;
  for(var i=0;i<value.length;i++){n=n*BigInt(64)+BigInt(alphabet.indexOf(value[i]));bits+=6;}
  if(n%BigInt(4)!==BigInt(0))return null;return n/BigInt(4);
}
// SP 800-56A rev. 3, 5.6.2.3.4 (ECC Partial Public-Key Validation) for P-256:
// not the point at infinity, coordinates in [0, p-1], and on the curve.
function p256PublicPoint(jwk) {
  if(!jwk || jwk.kty!=='EC' || jwk.crv!=='P-256')return false;
  var x=p256Coordinate(jwk.x),y=p256Coordinate(jwk.y);if(x===null || y===null)return false;
  var p=BigInt('0xffffffff00000001000000000000000000000000ffffffffffffffffffffffff'),b=BigInt('0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b');
  if(x>=p || y>=p || x===BigInt(0) && y===BigInt(0))return false;
  return (y*y)%p===((x*x%p)*x+(p-BigInt(3))*x+b)%p;
}
// A client authentication JWT (RFC 7523 3, CIMD 03 4, RFC 8725 3.11): explicitly
// typed when typed, signed with an allowed algorithm (the registered one when
// the client registered one), issued and subject the client itself, for this
// issuer or its token endpoint, unexpired, with a jti.
function clientAssertionClaims(decoded,client,cfg,now,legacyAudience) {
  if(!decoded || decoded.valid!==true || decoded.unsecured)return false;
  var h=decoded.header,c=decoded.claims,method=client.token_endpoint_auth_method;
  var allowed=method==='private_key_jwt'?joseOffered(cfg).privateKey:method==='client_secret_jwt'?joseOffered(cfg).clientSecret:[];
  if(allowed.indexOf(h.alg)<0 || client.token_endpoint_auth_signing_alg!==undefined && h.alg!==client.token_endpoint_auth_signing_alg)return false;
  if(h.typ!==undefined && ['client-authentication+jwt','jwt'].indexOf(h.typ.toLowerCase())<0)return false;
  if(c.iss!==client.client_id || c.sub!==client.client_id || typeof c.jti!=='string' || !c.jti || c.jti.length>255)return false;
  if(!assertionAudience(c.aud,cfg,legacyAudience))return false;
  if(typeof c.exp!=='number' || !isFinite(c.exp) || c.exp<=now || c.exp>now+3600)return false;
  if(c.nbf!==undefined && (typeof c.nbf!=='number' || c.nbf>now+60) || c.iat!==undefined && (typeof c.iat!=='number' || c.iat>now+60))return false;
  return true;
}
// A software statement's claims (RFC 7591 2.3): signed, never unsecured, with an
// iss naming a software publisher this issuer trusts.
function softwareStatementIssuer(decoded,cfg) {
  if(!decoded || decoded.valid!==true || decoded.unsecured || decoded.header.alg!=='RS256' || typeof decoded.claims.iss!=='string')return null;
  var found=(cfg.softwareStatementIssuers || []).filter(function(issuer){return issuer && issuer.iss===decoded.claims.iss;});
  return found.length===1?found[0]:null;
}
// RFC 7591 2.3 and 3.1.1: the statement's metadata take precedence over the same
// members of the JSON body; the statement itself is not metadata to validate.
function softwareStatementMetadata(input,claims) {
  var merged=Object.assign({},input);
  Object.keys(claims).forEach(function(name){if(['iss','iat','exp','nbf','jti','aud','sub','software_statement','client_id','client_secret'].indexOf(name)<0)merged[name]=claims[name];});
  delete merged.software_statement;return merged;
}
// --- tokens stream: optional token-side features (each behind offers(cfg, ...)) ---
// RFC 9449 4.2-4.3 (DPoP-bound refresh tokens, OAuth 2.1 4.3.1): a proof for a
// token request is a JWS of type dpop+jwt, RS256, a public RSA key in its header,
// the token endpoint's method and URI, a jti and an iat. Its signature, time
// window and single use are the chart's checks.
function dpopProofShape(d,cfg) {
  if(!d || d.valid!==true || d.unsecured || !d.header || !d.claims)return false;
  var h=d.header,c=d.claims;
  return h.typ==='dpop+jwt' && h.alg==='RS256' && !!h.jwk && typeof h.jwk==='object' && !Array.isArray(h.jwk) && publicJWKS({keys:[h.jwk]}) &&
    c.htm==='POST' && dpopHtuMatches(c.htu,cfg.issuer+'/token') && dpopNonceShape(c.nonce) && typeof c.jti==='string' && /^[\x21-\x7e]{1,255}$/.test(c.jti) && typeof c.iat==='number' && isFinite(c.iat);
}
// RFC 7638 3.2: the thumbprint input of an RSA key: e, kty, n in that order, no whitespace.
function jwkThumbprintInput(jwk) {return '{"e":'+JSON.stringify(jwk.e)+',"kty":"RSA","n":'+JSON.stringify(jwk.n)+'}';}
// A self-contained refresh token (OAuth 2.1 4.3.2 implementation note): the
// grant it belongs to, signed by this issuer, typed rt+jwt so no other token
// of this issuer (access tokens at+jwt, ID tokens JWT) can stand in for it.
function selfContainedRefreshClaims(d,cfg,client) {
  return !!d && d.valid===true && !!d.header && d.header.typ==='rt+jwt' && !!d.claims && d.claims.iss===cfg.issuer && typeof d.claims.grant==='string' && d.claims.grant.length>0 && typeof d.claims.jti==='string' && d.claims.jti.length>0 && d.claims.client_id===client.client_id && typeof d.claims.exp==='number' && isFinite(d.claims.exp);
}
// The refresh token lifetime: 30 days, or 90 for a client still migrating from
// the plain PKCE method (OAuth 2.1 7.5.2: "extended-lifetime refresh tokens
// before discontinuing support for legacy authorization methods").
function refreshTokenLifetime(cfg,grant) {
  return offers(cfg,'pkce-plain-migration') && grant && grant.challenge_method==='plain'?7776000:2592000;
}
// The deployment's list of clients that still send plain PKCE challenges.
function plainPkceClient(cfg,client) {
  return offers(cfg,'pkce-plain-migration') && !!client && Array.isArray(cfg.plainPkceClients) && cfg.plainPkceClients.indexOf(client.client_id)>=0;
}
// OAuth 2.1 7.5.1, RFC 9700 2.1.1: a confidential OpenID client may omit PKCE
// when it uses the nonce; the request then carries no challenge at all.
function pkceNonceAlternative(req,client,cfg) {
  return offers(cfg,'pkce-nonce-alternative') && !!cfg.features.oidc && req.response_type==='code' && req.code_challenge===undefined && req.code_challenge_method===undefined && !!client && client.token_endpoint_auth_method!=='none' && has(req.scope,'openid') && typeof req.nonce==='string' && req.nonce.length>0;
}
// RFC 9068 2.2.1: the authentication information of the authorization response
// (acr, auth_time), fixed for every access token of the grant.
function accessAuthenticationClaims(cfg,grant) {
  if(!offers(cfg,'access-token-authentication-claims') || !grant || typeof grant.client_id!=='string')return {};
  var out={acr:'0'};
  if(grant.auth_time_verified===true && typeof grant.auth_time==='number' && isFinite(grant.auth_time))out.auth_time=grant.auth_time;
  return out;
}
// RFC 9068 2.2.3.1 with RFC 7643 4.1.2: groups, roles and entitlements as SCIM
// multi-valued attributes, each an array of {value, display?, type?, $ref?, primary?}.
function scimAuthorizationAttributes(record) {
  var out={};if(!record || typeof record!=='object')return out;
  ['groups','roles','entitlements'].forEach(function(name){
    var values=record[name];if(!Array.isArray(values))return;
    var clean=values.filter(function(v){return v && typeof v==='object' && typeof v.value==='string' && v.value.length>0;}).map(function(v){
      var item={value:v.value};
      if(typeof v.display==='string')item.display=v.display;
      if(typeof v.type==='string')item.type=v.type;
      if(name==='groups' && typeof v['$ref']==='string')item['$ref']=v['$ref'];
      if(name!=='groups' && v.primary===true)item.primary=true;
      return item;
    });
    if(clean.length)out[name]=clean;
  });
  return out;
}
// OIDC Registration 2: with an encryption alg and no enc, the enc is A128CBC-HS256.
function encryptionDefaults(c) {
  var out=Object.assign({},c);
  [['id_token_encrypted_response_alg','id_token_encrypted_response_enc'],['userinfo_encrypted_response_alg','userinfo_encrypted_response_enc'],['request_object_encryption_alg','request_object_encryption_enc']].forEach(function(pair){if(out[pair[0]]!==undefined && out[pair[1]]===undefined)out[pair[1]]='A128CBC-HS256';});
  return out;
}
// RFC 7009 2.3 (JSONP): the qualified name of a JavaScript function, and the
// answer that calls it: with nothing on success, with the error otherwise.
function jsonpCallbackName(value) {
  return typeof value==='string' && value.length<=128 && /^[A-Za-z_$][A-Za-z0-9_$]*(?:\.[A-Za-z_$][A-Za-z0-9_$]*)*$/.test(value);
}
function revocationJSONP(req,error) {
  return {requestId:req.requestId,status:200,headers:{'Cache-Control':'no-store','Content-Type':'application/javascript; charset=utf-8'},body:req.callback+'('+(error?JSON.stringify({error:error}):'')+');'};
}
// RFC 7662 2.2: an active introspection answer. The optional members (iat, nbf,
// jti, username), a service-specific member, the caller's view of the scope and
// a sender constraint's cnf are added only where the profile offers them.
function introspectionResponse(cfg,client,claims,family,account,refreshToken) {
  var body={active:true,scope:claims.scope,client_id:claims.client_id,token_type:'Bearer',sub:claims.sub,aud:claims.aud,iss:claims.iss};
  if(Number.isInteger(claims.exp))body.exp=claims.exp;
  var views=cfg.introspectionScopeViews;
  if(offers(cfg,'introspection-resource-views') && views && typeof views==='object' && typeof views[client.client_id]==='string'){
    var visible=words(body.scope).filter(function(s){return has(views[client.client_id],s);}).join(' ');
    if(visible)body.scope=visible;else delete body.scope;
  }
  if(offers(cfg,'introspection-optional-members')){
    if(!refreshToken){
      if(Number.isInteger(claims.iat))body.iat=claims.iat;
      if(Number.isInteger(claims.nbf))body.nbf=claims.nbf;
      if(typeof claims.jti==='string' && claims.jti.length>0)body.jti=claims.jti;
    }
    if(account && typeof account.userName==='string' && account.userName.length>0)body.username=account.userName;
    if(family && Number.isInteger(family.expires))body['urn:corpo:introspection:grant_expires']=family.expires;
  }
  if(offers(cfg,'dpop-refresh-binding') && claims.cnf && typeof claims.cnf.jkt==='string')body.cnf={jkt:claims.cnf.jkt};
  // RFC 9449 6.2: a DPoP-bound access token is introspected with its key's
  // thumbprint, and its token_type, when given, is DPoP.
  if(offers(cfg,'dpop-access-binding') && !refreshToken && claims.cnf && typeof claims.cnf.jkt==='string'){body.cnf={jkt:claims.cnf.jkt};body.token_type='DPoP';}
  return body;
}

// ---- OpenID Connect Core 5: Claims (the "oidc" workstream) ----
// OIDC Core 5.4: the Standard Claims each scope value requests.
function scopeClaimNames(scope) {
  var byScope={profile:['name','family_name','given_name','middle_name','nickname','preferred_username','profile','picture','website','gender','birthdate','zoneinfo','locale','updated_at'],email:['email','email_verified'],address:['address'],phone:['phone_number','phone_number_verified']};
  var out=[];words(scope).forEach(function(s){(byScope[s]||[]).forEach(function(name){if(out.indexOf(name)<0)out.push(name);});});
  return out;
}
function standardClaim(name) {return scopeClaimNames('profile email address phone').indexOf(name)>=0;}
// OIDC Core 5.2: a Claim Name with a language tag, "family_name#ja-Kana-JP".
function claimBase(name) {return String(name).split('#')[0];}
function claimTag(name) {var at=String(name).indexOf('#');return at<0?'':String(name).slice(at+1);}
// OIDC Core 5.5.1: "The value of the value member MUST be a valid value for the
// Claim being requested": the types of OIDC Core 5.1 (and 2 for auth_time, acr).
function claimValueValid(name,value) {
  var base=claimBase(name);
  if(['email_verified','phone_number_verified'].indexOf(base)>=0)return typeof value==='boolean';
  if(['updated_at','auth_time'].indexOf(base)>=0)return typeof value==='number' && isFinite(value);
  if(base==='address')return !!value && typeof value==='object' && !Array.isArray(value);
  return typeof value==='string';
}
// OIDC Core 5.5 and 5.5.1: the claims request's userinfo and id_token members are
// objects whose member values are null or objects; essential is a boolean, value
// and values valid values. Other members, at either level, are ignored.
function claimsRequestValid(claims) {
  if(!claims || typeof claims!=='object' || Array.isArray(claims))return false;
  return ['userinfo','id_token'].every(function(member){
    var m=claims[member];if(m===undefined)return true;
    if(!m || typeof m!=='object' || Array.isArray(m))return false;
    return Object.keys(m).every(function(name){
      var spec=m[name];if(spec===null)return true;
      if(typeof spec!=='object' || Array.isArray(spec))return false;
      if(spec.essential!==undefined && typeof spec.essential!=='boolean')return false;
      if(spec.value!==undefined && !claimValueValid(name,spec.value))return false;
      return spec.values===undefined || Array.isArray(spec.values) && spec.values.length>0 && spec.values.every(function(v){return claimValueValid(name,v);});
    });
  });
}
// The claims request an issuer honours: none unless it offers the claims parameter.
function claimsRequest(req,cfg) {return offers(cfg,'claims-parameter') && req.claimsObject && claimsRequestValid(req.claimsObject)?req.claimsObject:null;}
function sameValue(a,b) {return a===b || !!a && !!b && typeof a==='object' && typeof b==='object' && JSON.stringify(a)===JSON.stringify(b);}
// OIDC Core 5.5.1: an equality comparison with value, or with one of values.
function claimMatches(spec,value) {
  if(!spec)return true;
  if(spec.value!==undefined)return sameValue(spec.value,value);
  if(spec.values!==undefined)return spec.values.some(function(v){return sameValue(v,value);});
  return true;
}
// OIDC Core 5.5.1: "If the Claim was sub, a mismatch MUST cause the authentication to fail."
function claimsSubjectAccepted(request,sub) {
  if(!request)return true;
  return ['userinfo','id_token'].every(function(member){var spec=request[member] && request[member].sub;return !spec || claimMatches(spec,sub);});
}
// OIDC Core 5.5.1.1: an Essential acr with value or values this provider cannot
// return is a failed authentication; the only context it performs is "0".
function claimsAcrAccepted(request) {
  var spec=request && request.id_token && request.id_token.acr;
  return !spec || spec.essential!==true || claimMatches(spec,'0');
}
function claimsAuthTimeEssential(request) {var spec=request && request.id_token && request.id_token.auth_time;return !!spec && spec.essential===true;}
// OIDC Core 5.5: "When the userinfo member is used, the request MUST also use a
// response_type value that results in an Access Token being issued".
function claimsUserinfoAllowed(request,responseType) {return !request || request.userinfo===undefined || responseType!=='id_token';}
// OIDC Core 5.2: the Claims whose values are, or reference, human-readable text.
function humanReadableClaim(base) {return ['name','family_name','given_name','middle_name','nickname','profile','picture','website','address'].indexOf(base)>=0;}
function languageMatches(tag,wanted) {
  var a=String(tag).toLowerCase(),b=String(wanted).toLowerCase();return a===b || a.indexOf(b+'-')===0;
}
// OIDC Core 5.1.1: the address, with only the fields the End-User releases
// ("MAY return only a subset"); a formatted value composed from the components
// when the record has none, so both represent the same address (newlines "\n").
function addressClaim(address,release) {
  if(!address || typeof address!=='object')return undefined;
  var fields=['formatted','street_address','locality','region','postal_code','country'],out={};
  fields.forEach(function(name){if(typeof address[name]==='string' && address[name])out[name]=address[name];});
  if(out.formatted===undefined && out.street_address!==undefined)out.formatted=[out.street_address,[out.locality,out.region,out.postal_code].filter(Boolean).join(' '),out.country].filter(Boolean).join('\n');
  if(Array.isArray(release))Object.keys(out).forEach(function(name){if(release.indexOf(name)<0)delete out[name];});
  return Object.keys(out).length?out:undefined;
}
// OIDC Core 5.2 and 5.5.2: the version of a human-readable Claim to return, as
// [Claim Name, value]. A version in a requested language comes under its tagged
// name; otherwise the default version, and when languages were requested that it
// is not in, under a name tagged with its own language.
function localizedClaim(record,name,locales,languages) {
  var claims=record.claims || {},base=claimBase(name),tag=claimTag(name);
  if(!languages || !humanReadableClaim(base))return tag || claims[name]===undefined?null:[name,claims[name]];
  var tagged=Object.keys(claims).filter(function(key){return claimBase(key)===base && claimTag(key);});
  if(tag){var exact=tagged.filter(function(key){return claimTag(key).toLowerCase()===tag.toLowerCase();})[0];return exact?[exact,claims[exact]]:null;}
  var wanted=words(locales);
  for(var i=0;i<wanted.length;i++){var found=tagged.filter(function(key){return languageMatches(claimTag(key),wanted[i]);})[0];if(found)return [found,claims[found]];}
  if(claims[base]===undefined)return null;
  if(wanted.length && typeof record.language==='string' && !wanted.some(function(w){return languageMatches(record.language,w);}))return [base+'#'+record.language,claims[base]];
  return [base,claims[base]];
}
// The Claims released to one destination: those its scope values name and those
// requested for it by name, each present in the End-User's record and matching
// any value or values requested. Absent Claims are no error, Essential or not
// (OIDC Core 5.5.1). Only Standard Claims are released; other names are ignored.
function releaseClaims(record,names,requested,locales,languages) {
  var out={},all=names.slice();if(!record)return out;
  if(requested)Object.keys(requested).forEach(function(name){if(all.indexOf(name)<0)all.push(name);});
  all.forEach(function(name){
    if(!standardClaim(claimBase(name)))return;
    var picked=localizedClaim(record,name,locales,languages);if(!picked)return;
    var value=claimBase(name)==='address'?addressClaim(picked[1],record.address_release):picked[1];
    if(value===undefined || requested && !claimMatches(requested[name],value))return;
    out[picked[0]]=value;
  });
  return out;
}
// What an authorization releases about the End-User, fixed when it is granted:
// the subject the client sees, the Claims for the ID token and for UserInfo. The
// scope's Claims go to UserInfo when an Access Token is issued, else into the ID
// token (OIDC Core 5.4); the claims parameter adds to either (5.5).
function oidcRelease(record,req,sub,cfg) {
  var request=claimsRequest(req,cfg),languages=offers(cfg,'claims-languages'),locales=languages?req.claims_locales:undefined;
  var accessToken=req.response_type!=='id_token';
  var idToken=releaseClaims(record,accessToken?[]:scopeClaimNames(req.scope),request && request.id_token,locales,languages);
  var userinfo=accessToken?releaseClaims(record,scopeClaimNames(req.scope),request && request.userinfo,locales,languages):{};
  if(accessToken && offers(cfg,'aggregated-claims'))Object.assign(userinfo,claimSources(record,scopeClaimNames(req.scope),request && request.userinfo,userinfo));
  idToken.sub=sub;userinfo.sub=sub;
  return {sub:sub,idToken:idToken,userinfo:userinfo};
}
// OIDC Core 8.1: the Sector Identifier of a pairwise client, the host of its
// sector_identifier_uri (https) or of its one registered redirect host; null
// when there is none to use.
function sectorIdentifier(client) {
  if(typeof client.sector_identifier_uri==='string'){var s=uri(client.sector_identifier_uri);return s && s.scheme==='https'?s.host:null;}
  var hosts=[];(client.redirect_uris || []).forEach(function(value){var u=uri(value);var host=u?(u.host || u.scheme):'';if(hosts.indexOf(host)<0)hosts.push(host);});
  return hosts.length===1 && hosts[0]?hosts[0]:null;
}
function pairwiseClient(client,cfg) {return offers(cfg,'pairwise-subjects') && client.subject_type==='pairwise';}
// Whether an OpenID authorization fixes what it releases (oidcRelease): with an
// optional Claims feature offered, or scope values that request Claims. Without
// them the subject alone is released and nothing more is looked up.
function oidcReleaseNeeded(req,client,cfg) {
  return !!cfg.features.oidc && has(req.scope,'openid') && (scopeClaimNames(req.scope).length>0 || ['claims-parameter','claims-languages','pairwise-subjects','aggregated-claims','id-token-encryption','userinfo-signing','userinfo-encryption'].some(function(feature){return offers(cfg,feature);}));
}
// OIDC Core 10.2: the recipient's key to encrypt to, from its JWK Set: a key for
// encryption ("use":"enc" or none) of the algorithm's type. With several, the
// one chosen must have a kid, which goes in the JOSE Header.
function encryptionKey(keys,alg) {
  if(!Array.isArray(keys))return null;
  var usable=keys.filter(function(k){
    if(!k || typeof k!=='object' || k.use!==undefined && k.use!=='enc' || k.alg!==undefined && k.alg!==alg)return false;
    if(Array.isArray(k.key_ops) && k.key_ops.indexOf(alg==='ECDH-ES'?'deriveKey':'wrapKey')<0 && k.key_ops.indexOf('encrypt')<0 && k.key_ops.indexOf('deriveBits')<0)return false;
    return alg==='RSA-OAEP-256'?k.kty==='RSA' && typeof k.n==='string' && typeof k.e==='string':alg==='ECDH-ES'?k.kty==='EC' && k.crv==='P-256' && typeof k.x==='string' && typeof k.y==='string':false;
  });
  if(!usable.length || usable.length>1 && typeof usable[0].kid!=='string')return null;
  var k=usable[0];
  return {kid:k.kid,jwk:k.kty==='EC'?{kty:'EC',crv:k.crv,x:k.x,y:k.y}:{kty:'RSA',n:k.n,e:k.e}};
}
// The JWE request of the crypto processor for a recipient key and payload.
function encryptionRequest(key,alg,enc,plaintext,nested) {
  return Object.assign({plaintext:plaintext,alg:alg,enc:enc || 'A128CBC-HS256',jwk:key.jwk},nested===false?{}:{cty:'JWT'},typeof key.kid==='string'?{kid:key.kid}:{});
}
function idTokenEncryption(client,cfg) {return offers(cfg,'id-token-encryption') && !!client && typeof client.id_token_encrypted_response_alg==='string';}
// A client metadata refusal caused by this issuer's own trust or policy rather
// than by an invalid document (CIMD 03 "Metadata Discovery Errors").
function policyRefusal(error) {
  return !!error && ['MCP requires HTTPS or a loopback redirect','This issuer accepts only private_key_jwt client documents','Unsupported client authentication'].indexOf(error.error_description)>=0;
}
// The document the CIMD Service publishes for posted metadata: a client that
// supplies its public keys authenticates with them (CIMD 03 4: clients able to
// keep private keys SHOULD use private_key_jwt), and every document lists the
// methods it supports, even when that is only "none".
function serviceDocumentInput(metadata,cfg) {
  if(!metadata || typeof metadata!=='object' || Array.isArray(metadata))return metadata;
  var out=Object.assign({},metadata,{client_id:undefined});
  if(offers(cfg,'jwt-client-authentication') && out.token_endpoint_auth_method===undefined && (out.jwks!==undefined || out.jwks_uri!==undefined))out.token_endpoint_auth_method='private_key_jwt';
  if(offers(cfg,'jwt-client-authentication') && out.token_endpoint_auth_methods_supported===undefined)out.token_endpoint_auth_methods_supported=[out.token_endpoint_auth_method===undefined?'none':out.token_endpoint_auth_method];
  return out;
}
// OIDC Core 5.6.2: Aggregated and Distributed Claims. The End-User's record names
// Claims Providers: an aggregated source carries the provider's JWT, a distributed
// one its endpoint and an access token. A requested Claim that is not released
// as a Normal Claim and that a source has is referenced by _claim_names; the OP
// may omit Claims a source has that were not requested.
function claimSources(record,names,requested,released) {
  var sources=record && record.sources;if(!sources || typeof sources!=='object')return {};
  var wanted=names.slice();if(requested)Object.keys(requested).forEach(function(name){if(wanted.indexOf(name)<0)wanted.push(name);});
  var claimNames={},used={};
  Object.keys(sources).forEach(function(id){
    var source=sources[id];if(!source || !Array.isArray(source.claims))return;
    source.claims.forEach(function(name){if(wanted.indexOf(name)>=0 && released[name]===undefined && claimNames[name]===undefined){claimNames[name]=id;used[id]=true;}});
  });
  var ids=Object.keys(used);if(!ids.length)return {};
  var claimSourcesOut={};
  ids.forEach(function(id){var s=sources[id];claimSourcesOut[id]=typeof s.JWT==='string'?{JWT:s.JWT}:Object.assign({endpoint:s.endpoint},typeof s.access_token==='string'?{access_token:s.access_token}:{});});
  return {_claim_names:claimNames,_claim_sources:claimSourcesOut};
}
// OIDC Core 5.3.2: a signed UserInfo response is a JWT with the OP as iss and the
// client in aud.
function userinfoJWTClaims(body,cfg,clientId) {return Object.assign({},body,{iss:cfg.issuer,aud:clientId});}
function userinfoSigned(client,cfg) {return offers(cfg,'userinfo-signing') && !!client && client.userinfo_signed_response_alg==='RS256';}
function userinfoEncrypted(client,cfg) {return offers(cfg,'userinfo-encryption') && !!client && typeof client.userinfo_encrypted_response_alg==='string';}
// Whether an issuer can release more than the subject (see oidcReleaseNeeded).
function oidcClaimsOffered(cfg) {
  return scopeClaimNames(cfg.scopes).length>0 || ['claims-parameter','claims-languages','pairwise-subjects','aggregated-claims','id-token-encryption','userinfo-signing','userinfo-encryption'].some(function(feature){return offers(cfg,feature);});
}
// The End-User's record of Claims from what the authentication returned: the
// Standard Claims (with their language-tagged versions), the language of the
// untagged ones, the address fields the End-User releases, and the Claims
// Providers that hold more (OIDC Core 5.1, 5.2, 5.6.2). Null when there is none.
function profileFromIdentity(identity) {
  var p=identity && identity.profile;if(!p || typeof p!=='object' || !p.claims || typeof p.claims!=='object')return null;
  var claims={};Object.keys(p.claims).forEach(function(name){if(standardClaim(claimBase(name)) && claimValueValid(name,p.claims[name]))claims[name]=p.claims[name];});
  var out={claims:claims};
  if(typeof p.language==='string' && /^[A-Za-z]{2,8}(-[A-Za-z0-9]{1,8})*$/.test(p.language))out.language=p.language;
  if(Array.isArray(p.address_release))out.address_release=p.address_release.filter(function(f){return typeof f==='string';});
  if(p.sources && typeof p.sources==='object' && !Array.isArray(p.sources))out.sources=p.sources;
  return out;
}
// A link the consent page shows: the client's value for the person's locales
// (RFC 7591 2.2), and only an https URL.
function consentLink(client,name,locales) {
  var value=localizedValue(client,name,locales);
  return typeof value==='string' && uri(value) && uri(value).scheme==='https'?value:'';
}
// The language of the pages shown to the person: the first of ui_locales this
// issuer offers (OIDC Core 3.1.2.1), English otherwise.
function userInterfaceLocale(locales) {
  var offered=['en','fr'],wanted=words(locales);
  for(var i=0;i<wanted.length;i++){var primary=wanted[i].toLowerCase().split('-')[0];if(offered.indexOf(primary)>=0)return primary;}
  return 'en';
}
// A Claims Provider's Claims, those asked for when names are given; never a sub,
// iss or other JWT member of its own (OIDC Core 5.6.2).
function sourceClaims(held,names) {
  var out={};if(!held || typeof held!=='object')return out;
  Object.keys(held).forEach(function(name){if(['sub','iss','aud','iat','exp','nbf','jti'].indexOf(name)<0 && (!Array.isArray(names) || names.indexOf(name)>=0))out[name]=held[name];});
  return out;
}
// The token endpoint authentication methods that rest on a secret the server issues.
function sharedSecretMethod(method){return ['client_secret_basic','client_secret_post','client_secret_jwt'].indexOf(method)>=0;}

// ---- A relying party's checks (charts/oidc-rp.scxml, the oidc workstream) ----
// OAuth 2.0 Multiple Response Type Encoding 5 and RFC 6749 4.2.2: what a response
// of a response type carries, and where; '' when it conforms.
function authorizationResponseProblem(params,responseType) {
  if(!params || typeof params!=='object')return 'no parameters';
  if(params.error!==undefined)return 'error';
  if(responseType!=='code' && params._delivery!=='fragment')return 'not in the fragment';
  if(has(responseType,'code') && (typeof params.code!=='string' || !params.code))return 'no code';
  if(has(responseType,'id_token') && (typeof params.id_token!=='string' || !params.id_token))return 'no ID token';
  if(has(responseType,'token') && (typeof params.access_token!=='string' || !params.access_token || String(params.token_type).toLowerCase()!=='bearer'))return 'no access token';
  if(!has(responseType,'token') && params.access_token!==undefined)return 'an access token it did not ask for';
  return '';
}
// OIDC Core 3.1.3.7 and 3.2.2.11: an ID token's Claims for this client; '' when valid.
function idTokenProblem(claims,expect) {
  if(!claims || typeof claims!=='object')return 'no Claims';
  if(claims.iss!==expect.issuer)return 'another issuer';
  var aud=Array.isArray(claims.aud)?claims.aud:[claims.aud];
  if(aud.indexOf(expect.clientId)<0)return 'another audience';
  if(aud.length>1 && claims.azp!==expect.clientId)return 'no authorized party';
  if(typeof claims.exp!=='number' || claims.exp<=expect.now)return 'expired';
  if(typeof claims.iat!=='number' || claims.iat>expect.now+60)return 'issued in the future';
  if(expect.nonce!==undefined && claims.nonce!==expect.nonce)return 'another nonce';
  if(typeof claims.sub!=='string' || !claims.sub)return 'no subject';
  // OIDC Core 3.1.3.7: "If the acr Claim was requested, the Client SHOULD check
  // that the asserted Claim Value is appropriate."
  if(Array.isArray(expect.acceptableAcr) && expect.acceptableAcr.indexOf(claims.acr)<0)return 'an inappropriate acr';
  return '';
}
// RFC 7638 3: the JWK Thumbprint input, the required members in lexicographic order.
function thumbprintInput(jwk) {
  if(!jwk || typeof jwk!=='object')return null;
  if(jwk.kty==='RSA' && typeof jwk.n==='string' && typeof jwk.e==='string')return JSON.stringify({e:jwk.e,kty:'RSA',n:jwk.n});
  if(jwk.kty==='EC' && typeof jwk.crv==='string' && typeof jwk.x==='string' && typeof jwk.y==='string')return JSON.stringify({crv:jwk.crv,kty:'EC',x:jwk.x,y:jwk.y});
  return null;
}
// OIDC Core 7.4: sub_jwk is a bare public key, never an X.509 certificate chain
// and never a private key.
function bareJWK(jwk) {return !!thumbprintInput(jwk) && ['d','p','q','dp','dq','qi','k','x5c','x5u','x5t'].every(function(name){return jwk[name]===undefined;});}
// OIDC Core 4: target_link_uri is followed only to this relying party.
function targetLinkAllowed(target,origin) {
  var u=uri(target),o=uri(origin);return !!u && !!o && u.scheme==='https' && u.scheme===o.scheme && u.authority.toLowerCase()===o.authority.toLowerCase() && u.fragment===undefined;
}
function httpsIssuer(value) {var u=uri(value);return !!u && u.scheme==='https' && !!u.authority && u.query===undefined && u.fragment===undefined;}
// OIDC Core 5.6.2: the sources a UserInfo response refers to, each with the Claim
// Names it holds: [{id, names, JWT} | {id, names, endpoint, access_token}].
function claimSourceList(info) {
  var names=info && info._claim_names,sources=info && info._claim_sources;if(!names || !sources || typeof names!=='object' || typeof sources!=='object')return [];
  return Object.keys(sources).map(function(id){var s=sources[id]||{};return Object.assign({id:id,names:Object.keys(names).filter(function(n){return names[n]===id;})},typeof s.JWT==='string'?{JWT:s.JWT}:{endpoint:s.endpoint,access_token:s.access_token});}).filter(function(s){return s.names.length && (s.JWT || typeof s.endpoint==='string');});
}
// The Claims a source's JWT holds for the names that refer to it. A Claim the
// source does not return is simply not there, as any Claim not returned.
function sourceClaimValues(claims,names) {var out={};names.forEach(function(n){if(claims && claims[n]!==undefined)out[n]=claims[n];});return out;}
function withoutClaimSources(info) {var out=Object.assign({},info);delete out._claim_names;delete out._claim_sources;return out;}
// OIDC Core 7.3: a Self-Issued OP's request; '' when it is one, else the error.
function selfIssuedRequestProblem(req) {
  if(typeof req._length==='number' && req._length>2048)return 'invalid_request';
  var client=uri(req.client_id);if(!client || client.scheme!=='https' && !(client.scheme==='http' && client.host==='localhost') || client.fragment!==undefined)return 'invalid_client';
  if(req.redirect_uri!==undefined && req.redirect_uri!==req.client_id)return 'invalid_request';
  if(req.response_type!=='id_token')return 'unsupported_response_type';
  if(!has(req.scope,'openid'))return 'invalid_scope';
  // "Encrypting content to Self-Issued OPs is not supported."
  if(typeof req.id_token_hint==='string' && req.id_token_hint.split('.').length===5 || typeof req.request==='string' && req.request.split('.').length===5)return 'invalid_request';
  if(req.request_uri!==undefined)return 'request_uri_not_supported';
  if(req.registration!==undefined && !registrationObject(req.registration))return 'invalid_registration';
  if(req.claims!==undefined && !claimsRequestValid(claimsObject(typeof req.claims==='string'?req.claims:JSON.stringify(req.claims))))return 'invalid_request';
  return '';
}
// OIDC Core 7.2.1: the registration parameter, a JSON object of client metadata.
function registrationObject(value) {
  var o=typeof value==='string'?claimsObject(value):value;return o && typeof o==='object' && !Array.isArray(o)?o:null;
}
// OIDC Core 7.4: "all Claims returned MUST be in the ID Token": those the scope
// values request and those the claims parameter requests for either member.
function selfIssuedClaims(record,req) {
  var request=req.claims===undefined?null:claimsObject(typeof req.claims==='string'?req.claims:JSON.stringify(req.claims)),requested=null;
  if(request){requested={};['userinfo','id_token'].forEach(function(m){if(request[m])Object.keys(request[m]).forEach(function(n){requested[n]=request[m][n];});});}
  return releaseClaims(record,scopeClaimNames(req.scope),requested,undefined,false);
}
// Encrypted access tokens (OAuth 2.1 7.4.3, RFC 9068 4): a nested JWT, the signed
// access token encrypted to the key the resource server registered, with the
// algorithms it registered (cfg.resourceEncryption: {alg, enc, jwk, kid?}).
function compactJWE(token) {return typeof token==='string' && token.split('.').length===5;}
function accessTokenEncryption(cfg) {
  var e=cfg && cfg.resourceEncryption;
  return offers(cfg,'access-token-encryption') && !!e && typeof e==='object' && ['RSA-OAEP-256','ECDH-ES'].indexOf(e.alg)>=0 && typeof e.enc==='string' && !!e.jwk && typeof e.jwk==='object'?e:null;
}
function negotiatedDecryption(d,cfg) {
  var e=accessTokenEncryption(cfg);
  return !!e && !!d && d.valid===true && !!d.header && d.header.alg===e.alg && d.header.enc===e.enc && d.header.cty==='JWT' && typeof d.plaintext==='string';
}
// RFC 9470: the most seconds since the End-User's authentication a step-up tool
// of the resource accepts.
function stepUpMaxAge(cfg){return Number.isSafeInteger(cfg.stepUpMaxAge) && cfg.stepUpMaxAge>=0?cfg.stepUpMaxAge:300;}
// The origin (RFC 6454) of an https URL, as a browser serializes it for
// postMessage: scheme, lower-case host and a port other than 443.
function webMessageOrigin(value) {
  var u=uri(value);if(!u || u.scheme!=='https' || !u.authority)return null;
  var port=/:([0-9]+)$/.exec(u.authority);return 'https://'+u.host+(port && port[1]!=='443'?':'+port[1]:'');
}
// The first bytes of a base64 string, as numbers (chart code has no atob everywhere).
function base64Prefix(data,count) {
  var alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/',bits=0,value=0,out=[];
  for(var i=0;i<data.length && out.length<count;i++){var c=alphabet.indexOf(data[i]);if(c<0)break;value=value<<6|c;bits+=6;if(bits>=8){bits-=8;out.push(value>>bits&255);}}
  return out;
}
// CIMD 03 "Displaying Logos to End-Users": a logo is shown only when its bytes
// are a valid raster image of the type it claims (PNG, JPEG, GIF or WebP, by
// their signatures), at most 64 KiB, and never SVG, which can carry script and
// so would not satisfy this issuer's content security policy.
function logoImage(document) {
  if(!document || typeof document.type!=='string' || typeof document.data!=='string' || !document.data || document.data.length>87384 || !/^[A-Za-z0-9+/]+={0,2}$/.test(document.data))return false;
  var b=base64Prefix(document.data,12),starts=function(bytes){return bytes.every(function(x,i){return b[i]===x;});};
  if(document.type==='image/png')return starts([0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a]);
  if(document.type==='image/jpeg')return starts([0xff,0xd8,0xff]);
  if(document.type==='image/gif')return starts([0x47,0x49,0x46,0x38]) && (b[4]===0x37 || b[4]===0x39) && b[5]===0x61;
  if(document.type==='image/webp')return starts([0x52,0x49,0x46,0x46]) && b[8]===0x57 && b[9]===0x45 && b[10]===0x42 && b[11]===0x50;
  return false;
}
// ---- OIDC Core 10.1, 10.2, 16.19: JOSE keyed by the client_secret ----
function utf8Length(value) {return typeof value==='string'?unescape(encodeURIComponent(value)).length:0;}
// "client_secret values MUST also contain at least the minimum of number of
// octets required for MAC keys for the particular algorithm used": 32 for HS256,
// and for "dir" the content key's size (16, 32 or 64 octets).
function secretKeyStrong(secret,octets) {return utf8Length(secret)>=Math.max(32,octets || 0);}
function contentKeyOctets(enc) {return ({A128GCM:16,A256GCM:32,'A128CBC-HS256':32,'A256CBC-HS512':64})[enc] || 0;}
function clientSecretKey(client) {return client && typeof client.client_secret_key==='string'?client.client_secret_key:'';}
// OIDC Core 10.1: an ID token MAC-signed (HS256) with the client_secret, for a
// client that registered id_token_signed_response_alg HS256.
function macIdToken(client,cfg) {return offers(cfg,'client-secret-jose') && !!client && client.id_token_signed_response_alg==='HS256';}
function dirEncryptionRequest(secret,enc,plaintext,nested) {return Object.assign({plaintext:plaintext,alg:'dir',enc:enc || 'A128CBC-HS256',secret:secret},nested===false?{}:{cty:'JWT'});}
// The front channel's ID token Claims (OIDC Core 3.2.2.10, 3.3.2.11).
function frontIdTokenClaims(cfg,req,client,subject,o) {
  return Object.assign({iss:cfg.issuer,sub:subject,aud:client.client_id,nonce:req.nonce,acr:'0',iat:o.currentTime,exp:o.currentTime+300},typeof o.authTime==='number'?{auth_time:o.authTime}:{},o.atHash?{at_hash:o.atHash}:{},o.cHash?{c_hash:o.cHash}:{},o.oidc?o.oidc.idToken:{});
}
// OIDC Core 16.11: c_hash in the Token Endpoint's ID token binds the response to
// the code it answers, for bindings that cannot bind them otherwise.
function tokenResponseBinding(req,cfg) {return offers(cfg,'token-response-binding') && req.grant_type==='authorization_code' && typeof req.code==='string';}
// A client assertion's aud. With assertion-audience-issuer-only (rfc7523bis
// 3.1, OAuth 2.1 2.4.2), the issuer identifier as its sole value, a string: the
// token endpoint URL, an array, anything else is refused. Otherwise, and for a
// legacy client a compatibility profile names, OIDC Core 9: the issuer or the
// token endpoint URL, alone or among other strings.
function assertionAudience(aud,cfg,legacyAudience) {
  if(offers(cfg,'assertion-audience-issuer-only') && legacyAudience!==true)return aud===cfg.issuer;
  var audiences=Array.isArray(aud)?aud:[aud];
  return audiences.length>0 && audiences.every(function(a){return typeof a==='string';}) && audiences.some(function(a){return a===cfg.issuer || a===cfg.issuer+'/token';});
}

// --- final-transport stream: ES256, mutual TLS, DPoP-bound access tokens, client attestation ---
// The key that verifies a client assertion (RFC 7523 3): an RSA key for RS256
// (requestObjectKey), or, with es256-signing and an ES256 header, the one public
// P-256 key of the client's set that is a point on the curve, allowed for
// signatures and ES256, with the header's kid when it names one.
function clientAssertionKey(keys,header,cfg) {
  if(!header || header.alg!=='ES256')return requestObjectKey(keys,header);
  if(!offers(cfg,'es256-signing') || !Array.isArray(keys))return null;
  var found=keys.filter(function(k){return k && p256PublicPoint(k) && k.d===undefined && (k.alg===undefined||k.alg==='ES256') && (k.use===undefined||k.use==='sig') && (header.kid===undefined||k.kid===header.kid);});
  return found.length===1?found[0]:null;
}
// The algorithm an ID token for client is signed with: ES256 when the issuer
// offers it and the client registered for it (OIDC Registration 2), else RS256.
function idTokenAlgorithm(client,cfg) {return offers(cfg,'es256-signing') && !!client && client.id_token_signed_response_alg==='ES256'?'ES256':'RS256';}
// The algorithm this deployment signs JWT access tokens with (RFC 9068 2.1): the
// deployment chooses ES256 with accessTokenSigningAlg when the profile offers it.
function accessTokenAlgorithm(cfg) {return offers(cfg,'es256-signing') && cfg.accessTokenSigningAlg==='ES256'?'ES256':'RS256';}


// ---- Final flows: stateless codes, the device grant, signed redirects ----
// RFC 7636 7.2: the grant a sealed (stateless) authorization code carries, once
// the crypto processor opened it with the server's own key, or null. Only a JWE
// sealed with "dir" and authenticated encryption, made by this issuer for a code.
function sealedCodeGrant(opened,cfg) {
  if(!opened || opened.valid!==true || !opened.header || opened.header.alg!=='dir' || opened.header.enc!=='A256GCM' || typeof opened.plaintext!=='string')return null;
  var grant;try{grant=JSON.parse(opened.plaintext);}catch(e){return null;}
  if(!grant || typeof grant!=='object' || Array.isArray(grant) || grant.typ!=='authorization_code' || grant.iss!==cfg.issuer || typeof grant.jti!=='string' || !grant.jti || typeof grant.client_id!=='string' || typeof grant.expires!=='number')return null;
  return grant;
}
// RFC 8628 3.4: the grant type of the device access token request.
function deviceGrantType() {return 'urn:ietf:params:oauth:grant-type:device_code';}
function deviceGrantOffered(cfg) {return offers(cfg,'device-authorization-grant') && cfg.features.grantTypes.indexOf(deviceGrantType())>=0;}
// RFC 8628 6.1: a user code of 8 characters from 20 consonants (no vowels, so no
// words, and no characters that look alike), about 34.5 bits, from a random value
// of the crypto processor; characters of the value that would bias it are skipped.
function deviceUserCode(randomValue) {
  var symbols='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_',alphabet='BCDFGHJKLMNPQRSTVWXZ',out='';
  for(var i=0;i<randomValue.length && out.length<8;i++){var n=symbols.indexOf(randomValue.charAt(i));if(n>=0 && n<60)out+=alphabet.charAt(n%20);}
  return out.length===8?out:'';
}
// RFC 8628 6.1: what the user typed, compared case-insensitively and without the
// dash and spaces shown for readability; '' when it cannot be a user code.
function normalizeUserCode(value) {
  if(typeof value!=='string' || value.length>32)return '';
  var code=value.toUpperCase().replace(/[\s-]/g,'');
  return /^[BCDFGHJKLMNPQRSTVWXZ]{8}$/.test(code)?code:'';
}
function displayUserCode(code) {return code.slice(0,4)+'-'+code.slice(4);}
// RFC 8628 3.5: what the token endpoint answers a poll of a device code record at
// time now: the error while the user has not decided, slow_down for a poll that
// came sooner than the interval, or 'approved'.
function devicePoll(record,client,now) {
  if(!record || record.client_id!==client.client_id)return 'invalid_grant';
  if(record.status==='consumed')return 'invalid_grant';
  if(record.expires<=now)return 'expired_token';
  if(record.status==='denied')return 'access_denied';
  if(record.last_poll>0 && now-record.last_poll<record.interval)return 'slow_down';
  if(record.status==='approved')return 'approved';
  return 'authorization_pending';
}
// RFC 9700 2.1 and 4.1.3: the redirect URI may be trusted without matching a
// registered one when the request that carried it is integrity-protected: here a
// Request Object signed with a key the client registered (RFC 9101), whose
// redirect_uri is the request's. Unsigned requests always match exactly.
function signedRedirectTrusted(cfg,signedRedirectUri,req) {
  return offers(cfg,'signed-request-redirect-trust') && typeof signedRedirectUri==='string' && signedRedirectUri.length>0 && req.redirect_uri===signedRedirectUri;
}
// Boolean client metadata the transport features add: RFC 9449 5.2
// (dpop_bound_access_tokens) and RFC 8705 3.4
// (tls_client_certificate_bound_access_tokens).
function transportClientFlag(name,cfg) {
  return name==='dpop_bound_access_tokens' && offers(cfg,'dpop-access-binding') || name==='tls_client_certificate_bound_access_tokens' && offers(cfg,'mtls-client-auth') ||
    name==='require_signed_request_object' && offers(cfg,'jwt-secured-authorization-request');
}
// RFC 8705 2.1.2: a tls_client_auth client registers exactly one way to match
// its certificate (here its subject DN or a DNS name of its subjectAltName);
// another client registers neither.
function mtlsMetadataConsistent(c) {
  var named=['tls_client_auth_subject_dn','tls_client_auth_san_dns'].filter(function(name){return c[name]!==undefined;});
  if(named.some(function(name){return typeof c[name]!=='string' || !c[name] || c[name].length>1024;}))return false;
  return c.token_endpoint_auth_method==='tls_client_auth'?named.length===1:named.length===0;
}
// RFC 8705 2.1: PKI mutual-TLS client authentication. The TLS layer (the
// gateway's transport) reports the client certificate the handshake proved
// possession of: whether it chains to a trusted CA, its subject DN (RFC 4514),
// its DNS subjectAltNames and its SHA-256 thumbprint. The certificate must be
// trusted and match the one value the client registered.
function mtlsClientAuthenticated(cert,client) {
  if(!cert || cert.trusted!==true || typeof cert.thumbprint!=='string' || !/^[A-Za-z0-9_-]{43}$/.test(cert.thumbprint) || !client)return false;
  if(typeof client.tls_client_auth_subject_dn==='string')return cert.subject===client.tls_client_auth_subject_dn;
  if(typeof client.tls_client_auth_san_dns==='string')return Array.isArray(cert.dnsNames) && cert.dnsNames.indexOf(client.tls_client_auth_san_dns.toLowerCase())>=0;
  return false;
}
// The confirmation (cnf, RFC 7800) of an access token: the DPoP key's RFC 7638
// thumbprint (RFC 9449 6.1) for a client registered for DPoP-bound access
// tokens that sent a proof, and the client certificate's SHA-256 thumbprint
// (RFC 8705 3.1) for one registered for certificate-bound tokens that presented
// a certificate. Unbound otherwise.
function accessConfirmation(cfg,client,req,jkt) {
  var cnf={};
  if(offers(cfg,'dpop-access-binding') && client && client.dpop_bound_access_tokens===true && typeof jkt==='string' && jkt)cnf.jkt=jkt;
  if(offers(cfg,'mtls-client-auth') && client && client.tls_client_certificate_bound_access_tokens===true && req && req.clientCertificate && typeof req.clientCertificate.thumbprint==='string')cnf['x5t#S256']=req.clientCertificate.thumbprint;
  return Object.keys(cnf).length?{cnf:cnf}:{};
}
// RFC 9449 5: the token type of an access token bound to a DPoP key.
function accessTokenType(cfg,client,jkt) {return Object.prototype.hasOwnProperty.call(accessConfirmation(cfg,client,null,jkt).cnf || {},'jkt')?'DPoP':'Bearer';}
// RFC 9449 5.2: a client registered with dpop_bound_access_tokens true must
// send a proof with every token request.
function dpopRequired(cfg,client) {return offers(cfg,'dpop-access-binding') && !!client && client.dpop_bound_access_tokens===true;}
// RFC 9449 4.2-4.3 and 7.1: a proof sent to the protected resource with a
// DPoP-bound access token: dpop+jwt, RS256 with a public RSA key in its header,
// the request's method and URI (the resource), a jti, an iat, and ath, the
// hash of the access token.
function resourceDpopProofShape(d,cfg,method) {
  if(!d || d.valid!==true || d.unsecured || !d.header || !d.claims)return false;
  var h=d.header,c=d.claims;
  return h.typ==='dpop+jwt' && h.alg==='RS256' && !!h.jwk && typeof h.jwk==='object' && !Array.isArray(h.jwk) && publicJWKS({keys:[h.jwk]}) && h.jwk.kty==='RSA' &&
    c.htm===method && dpopHtuMatches(c.htu,cfg.resource) && dpopNonceShape(c.nonce) && typeof c.jti==='string' && /^[\x21-\x7e]{1,255}$/.test(c.jti) && typeof c.iat==='number' && isFinite(c.iat) && typeof c.ath==='string' && /^[A-Za-z0-9_-]{43}$/.test(c.ath);
}
// RFC 9449 7.1 with RFC 9728 5.1: beside the Bearer challenge, a resource that
// takes DPoP-bound access tokens offers the DPoP scheme, with the algorithms it
// accepts and the resource metadata URL ("This parameter MAY also be used in
// WWW-Authenticate responses using authorization schemes other than Bearer").
// error is invalid_token when a token was presented, and none otherwise.
function dpopChallenge(cfg,error) {
  if(!offers(cfg,'dpop-access-binding'))return '';
  return ', DPoP algs="RS256", resource_metadata="'+cfg.resourceMetadata+'", scope="mcp:read"'+(error?', error="'+error+'"':'');
}
// draft-ietf-oauth-attestation-based-client-auth: a deployment that trusts
// client attesters (cfg.clientAttesters, [{iss, jwks}]) may require a client
// whose redirect URIs are loopback (a native app on the device, MCP's
// localhost redirect risk) to prove an attestation at the token endpoint.
function loopbackRedirects(client) {
  return !!client && Array.isArray(client.redirect_uris) && client.redirect_uris.some(function(uri){return /^http:\/\/(127\.0\.0\.1|\[::1\]|localhost)(:[0-9]+)?(\/|$)/i.test(uri);});
}
function clientAttesters(cfg) {return offers(cfg,'client-attestation') && Array.isArray(cfg.clientAttesters)?cfg.clientAttesters.filter(function(a){return a && typeof a.iss==='string' && a.jwks && Array.isArray(a.jwks.keys);}):[];}
function clientAttestationRequired(cfg,client) {return clientAttesters(cfg).length>0 && loopbackRedirects(client);}
// The Client Attestation JWT (draft section 5.1): typed
// oauth-client-attestation+jwt, issued by a trusted attester for this client
// (sub), unexpired, with the client instance's public key in cnf.jwk.
function clientAttestationShape(d,cfg,client,now) {
  if(!d || d.valid!==true || d.unsecured || !d.header || !d.claims || !client)return false;
  var h=d.header,c=d.claims,jwk=c.cnf && c.cnf.jwk;
  return h.typ==='oauth-client-attestation+jwt' && joseOffered(cfg).privateKey.indexOf(h.alg)>=0 && clientAttesters(cfg).some(function(a){return a.iss===c.iss;}) && c.sub===client.client_id &&
    typeof c.exp==='number' && isFinite(c.exp) && c.exp>now && typeof c.iat==='number' && isFinite(c.iat) && c.iat<=now+60 &&
    !!jwk && typeof jwk==='object' && !Array.isArray(jwk) && (jwk.kty==='RSA' && publicJWKS({keys:[jwk]}) || jwk.kty==='EC' && p256PublicPoint(jwk) && offers(cfg,'es256-signing'));
}
// The attester's key that verifies an attestation: by its iss and kid.
function clientAttesterKey(cfg,d) {
  var found=clientAttesters(cfg).filter(function(a){return a.iss===d.claims.iss;});
  return found.length===1?clientAssertionKey(found[0].jwks.keys,d.header,cfg):null;
}
// The Client Attestation PoP JWT (draft section 5.2): typed
// oauth-client-attestation-pop+jwt, signed by the attested instance key (its
// algorithm that key's), issued by the client for this issuer, recent, with a jti.
function clientAttestationPopShape(d,cfg,client,attestation,now) {
  if(!d || d.valid!==true || d.unsecured || !d.header || !d.claims || !attestation)return false;
  var h=d.header,c=d.claims,kty=attestation.claims.cnf.jwk.kty;
  return h.typ==='oauth-client-attestation-pop+jwt' && h.alg===(kty==='EC'?'ES256':'RS256') && (c.aud===cfg.issuer || Array.isArray(c.aud) && c.aud.length===1 && c.aud[0]===cfg.issuer) &&
    typeof c.jti==='string' && /^[\x21-\x7e]{1,255}$/.test(c.jti) && typeof c.iat==='number' && isFinite(c.iat) && Math.abs(c.iat-now)<=300 && (c.exp===undefined || typeof c.exp==='number' && c.exp>now) &&
    (c.challenge===undefined || typeof c.challenge==='string' && /^[\x21-\x7e]{1,255}$/.test(c.challenge));
}


// ---- Ledger stream: specifications of features already built (decision 10) ----
// RFC 7523 2.1 and 3 (feature jwt-bearer-grant): a JWT used as an authorization
// grant. The deployment names the issuers whose assertions it trusts
// (cfg.jwtBearerIssuers, [{iss, jwks}]); iss and aud are compared as simple
// strings (RFC 3986 6.2.1).
function jwtBearerGrantType() {return 'urn:ietf:params:oauth:grant-type:jwt-bearer';}
function jwtBearerGrantOffered(cfg) {return offers(cfg,'jwt-bearer-grant') && cfg.features.grantTypes.indexOf(jwtBearerGrantType())>=0;}
function jwtBearerIssuer(cfg,decoded) {
  if(!decoded || !decoded.claims || typeof decoded.claims.iss!=='string')return null;
  var found=(Array.isArray(cfg.jwtBearerIssuers)?cfg.jwtBearerIssuers:[]).filter(function(i){return i && i.iss===decoded.claims.iss && i.jwks && Array.isArray(i.jwks.keys);});
  return found.length===1?found[0]:null;
}
// The assertion's claims at time now: a signed JWT (never unsecured), an
// algorithm this server verifies, no critical extension it does not understand
// (RFC 7515 4.1.11), a trusted iss, a sub, this server as audience (its issuer
// identifier or its token endpoint), an unexpired exp no more than an hour away,
// nbf and iat not in the future (60 s of skew) and iat not older than a day, a
// jti of at most 255 characters when there is one. Other claims are ignored.
function jwtBearerAssertionClaims(decoded,cfg,now) {
  if(!decoded || decoded.valid!==true || decoded.unsecured || !decoded.header || !decoded.claims || typeof decoded.claims!=='object' || Array.isArray(decoded.claims))return false;
  var h=decoded.header,c=decoded.claims;
  if(joseOffered(cfg).privateKey.indexOf(h.alg)<0 || h.crit!==undefined || h.typ!==undefined && String(h.typ).toLowerCase()!=='jwt')return false;
  if(!jwtBearerIssuer(cfg,decoded) || typeof c.sub!=='string' || !c.sub || c.sub.length>255)return false;
  var audiences=Array.isArray(c.aud)?c.aud:[c.aud];
  if(!audiences.length || audiences.some(function(a){return typeof a!=='string';}) || audiences.indexOf(cfg.issuer)<0 && audiences.indexOf(cfg.issuer+'/token')<0)return false;
  if(typeof c.exp!=='number' || !isFinite(c.exp) || c.exp<=now || c.exp>now+3600)return false;
  if(c.nbf!==undefined && (typeof c.nbf!=='number' || !isFinite(c.nbf) || c.nbf>now+60))return false;
  if(c.iat!==undefined && (typeof c.iat!=='number' || !isFinite(c.iat) || c.iat>now+60 || c.iat<now-86400))return false;
  if(c.jti!==undefined && (typeof c.jti!=='string' || !/^[\x21-\x7e]{1,255}$/.test(c.jti)))return false;
  return true;
}
// The scope of a JWT bearer grant: the requested one within the client's and
// this server's, or the client's own; never an end user's sign-in scope.
function jwtBearerScope(req,client,cfg) {
  if(req.scope===undefined)return words(client.scope).filter(function(s){return ['openid','offline_access'].indexOf(s)<0 && has(cfg.scopes,s);}).join(' ');
  if(typeof req.scope!=='string' || !/^[\x21\x23-\x5b\x5d-\x7e]+(?: [\x21\x23-\x5b\x5d-\x7e]+)*$/.test(req.scope) || !subset(req.scope,client.scope) || !subset(req.scope,cfg.scopes) || has(req.scope,'openid') || has(req.scope,'offline_access'))return '';
  return req.scope;
}
// The confirmation a refresh token keeps (RFC 7800 cnf): the DPoP key's
// thumbprint when the request carried a proof (RFC 9449 5), and, for a public
// client registered for certificate-bound access tokens that presented a
// certificate, the certificate's thumbprint (RFC 8705 4: "it SHOULD also bind
// the refresh token to the respective certificate"). A rotated refresh token
// keeps the binding of the one it replaces.
function refreshConfirmation(cfg,client,req,jkt,grant) {
  var cnf=Object.assign({},grant && grant.cnf && typeof grant.cnf==='object'?grant.cnf:{});
  if(typeof jkt==='string' && jkt)cnf.jkt=jkt;
  if(offers(cfg,'mtls-client-auth') && client && client.token_endpoint_auth_method==='none' && client.tls_client_certificate_bound_access_tokens===true && req && req.clientCertificate && typeof req.clientCertificate.thumbprint==='string' && cnf['x5t#S256']===undefined)cnf['x5t#S256']=req.clientCertificate.thumbprint;
  return Object.keys(cnf).length?{cnf:cnf}:{};
}
// RFC 9449 4.3 (items 9 and the note after the list): htu matches the URI of the
// request, ignoring query and fragment, after syntax- and scheme-based
// normalization (RFC 3986 6.2.2, 6.2.3): scheme and host compared without case,
// the scheme's default port dropped, an empty path as "/", percent-encoded
// unreserved characters decoded and other percent-encodings in upper case.
function normalizedHTTPURI(value) {
  if(typeof value!=='string')return null;
  var m=/^([A-Za-z][A-Za-z0-9+.-]*):\/\/([^\/?#@]*)([^?#]*)(?:\?[^#]*)?(?:#[\s\S]*)?$/.exec(value);
  if(!m)return null;
  var scheme=m[1].toLowerCase();if(scheme!=='https' && scheme!=='http')return null;
  var host=m[2].toLowerCase(),port=/:([0-9]*)$/.exec(host);
  if(!host)return null;
  if(port && (port[1]==='' || scheme==='https' && port[1]==='443' || scheme==='http' && port[1]==='80'))host=host.slice(0,host.length-port[0].length);
  var path=(m[3] || '/').replace(/%([0-9A-Fa-f]{2})/g,function(all,hex){var c=String.fromCharCode(parseInt(hex,16));return /[A-Za-z0-9\-._~]/.test(c)?c:'%'+hex.toUpperCase();});
  return scheme+'://'+host+path;
}
function dpopHtuMatches(htu,uri) {var a=normalizedHTTPURI(htu);return a!==null && a===normalizedHTTPURI(uri);}
// RFC 9449 8.1: a nonce is 1*NQCHAR (%x21 / %x23-5B / %x5D-7E).
function dpopNonceShape(nonce) {return nonce===undefined || typeof nonce==='string' && /^[\x21\x23-\x5b\x5d-\x7e]{1,255}$/.test(nonce);}
// RFC 9449 8 (feature dpop-nonce): a deployment that wants proofs bound to a
// nonce it supplied (cfg.dpopNonce) requires one in every proof at its token
// endpoint.
function dpopNonceRequired(cfg) {return offers(cfg,'dpop-nonce') && cfg.dpopNonce===true;}
// ---- draft-ietf-oauth-attestation-based-client-auth-12 (feature client-attestation) ----
// The two client authentication methods of the draft (section 13.1): a Client
// Attestation with its PoP JWT, or with a DPoP proof as the PoP (combined mode).
function attestationMethod(method) {return method==='attest_jwt_client_auth' || method==='attest_jwt_client_auth_dpop';}
// Which proof of possession a request carries (section 6): the PoP header
// ('jwt'; a DPoP proof beside it is DPoP's own business), else a DPoP proof
// ('dpop', combined mode, where the token endpoint verifies DPoP). A client
// registered for one of the methods uses that method's proof; one that attests
// as an additional signal may use either. '' when there is no acceptable proof.
function attestationProofMode(cfg,client,req) {
  var mode=req.clientAttestationPoP!==undefined?'jwt':typeof req.dpop==='string' && (offers(cfg,'dpop-access-binding') || offers(cfg,'dpop-refresh-binding'))?'dpop':'';
  if(client && client.token_endpoint_auth_method==='attest_jwt_client_auth' && mode!=='jwt')return '';
  if(client && client.token_endpoint_auth_method==='attest_jwt_client_auth_dpop' && mode!=='dpop')return '';
  return mode;
}
// Section 5.1 ("fresh enough per local policy"): an attestation issued more than
// cfg.attestationMaxAge seconds ago (a day by default) is too old.
function attestationFresh(attestation,cfg,now) {return now-attestation.claims.iat<=(typeof cfg.attestationMaxAge==='number'?cfg.attestationMaxAge:86400);}
// Section 7 (challenges): a deployment that wants server-provided challenges in
// PoP JWTs (cfg.attestationChallenge) requires one in each.
function attestationChallengeRequired(cfg) {return offers(cfg,'client-attestation') && cfg.attestationChallenge===true;}
// RFC 7638 3.2: the members of a JWK's thumbprint input, in order, for an RSA or
// an EC key.
function jwkThumbprintMembers(jwk) {
  if(jwk && jwk.kty==='EC')return '{"crv":'+JSON.stringify(jwk.crv)+',"kty":"EC","x":'+JSON.stringify(jwk.x)+',"y":'+JSON.stringify(jwk.y)+'}';
  return jwkThumbprintInput(jwk);
}
// Client metadata of section 11: the algorithms a client signs its attestations
// and their proofs with (none never, and no symmetric algorithm for a proof), and
// the proof methods it supports, as registered in section 13.4.
function attestationClientMetadataValid(c) {
  var list=function(v){return v===undefined || Array.isArray(v) && v.length>0 && v.every(function(x,i){return typeof x==='string' && x.length>0 && v.indexOf(x)===i;});};
  if(!list(c.client_attestation_signing_alg_values_supported) || !list(c.client_attestation_pop_signing_alg_values_supported) || !list(c.client_attestation_pop_methods_supported))return false;
  if((c.client_attestation_signing_alg_values_supported || []).indexOf('none')>=0)return false;
  if((c.client_attestation_pop_signing_alg_values_supported || []).some(function(alg){return alg==='none' || /^HS/.test(alg);}))return false;
  return (c.client_attestation_pop_methods_supported || []).every(function(m){return ['attestation_pop_jwt','dpop_combined','none'].indexOf(m)>=0;});
}
// The client metadata of the attestation draft's section 11 (arrays, validated by
// attestationClientMetadataValid), kept where the profile offers client-attestation.
function attestationClientMetadataName(name,cfg) {return offers(cfg,'client-attestation') && ['client_attestation_signing_alg_values_supported','client_attestation_pop_signing_alg_values_supported','client_attestation_pop_methods_supported'].indexOf(name)>=0;}
// ---- RFC 9101 (feature jwt-secured-authorization-request) ----
// RFC 9101 10.5: a client (require_signed_request_object client metadata) or the
// deployment (cfg.requireSignedRequestObject, advertised as server metadata) may
// require every authorization request to be a signed Request Object.
function signedRequestObjectRequired(cfg,client) {return offers(cfg,'jwt-secured-authorization-request') && (cfg.requireSignedRequestObject===true || !!client && client.require_signed_request_object===true);}
// The requests RFC 9101's own rules govern: every request of a client or a
// deployment that requires signed Request Objects, and every request that is not
// an OpenID request (OIDC Core 6 governs those, and lets the query add parameters
// and an unsigned object).
function jarStrict(cfg,client,req) {return offers(cfg,'jwt-secured-authorization-request') && (signedRequestObjectRequired(cfg,client) || !has(req.scope,'openid'));}
// draft 12 at the resource (feature resource-client-attestation): a request
// that carries a Client Attestation, or any request where the deployment
// requires one (cfg.resourceAttestation), has it checked.
function resourceAttestationApplies(cfg,req) {return offers(cfg,'resource-client-attestation') && offers(cfg,'client-attestation') && (req.clientAttestation!==undefined || req.clientAttestationPoP!==undefined || cfg.resourceAttestation===true);}
