// Helpers the server verifier charts share (<script src="server-common.js"/>).
// Pure functions of their arguments: they read no session variable, perform no
// I/O (the probes do), and decide nothing on their own; each verdict is taken
// in a chart's state, where its claims are linked. The charts run in a plain
// ECMAScript realm (no URL, no TextEncoder), so URLs are parsed here.

// A verdict: claims judged at a state. status is passed, failed, not-claimed
// or not-observable; observation says what was seen (or why it cannot be).
function verdict(list, state, claims, status, observation) {
  return list.concat([{state: state, claims: claims, status: status, observation: String(observation || '')}]);
}
function judge(list, state, claims, ok, observation) {
  // 'absent': an optional member or condition the target does not use.
  if (ok === 'absent') return verdict(list, state, claims, 'not-claimed', String(observation) + ' (the target does not use it)');
  // 'unseen': nothing the target answered can show it (discovery got no
  // metadata, say): the claims are not observable in this run.
  if (ok === 'unseen') return verdict(list, state, claims, 'not-observable', String(observation));
  return verdict(list, state, claims, ok ? 'passed' : 'failed', observation);
}
// A judgement of one exchange: when it got no response at all (a refused
// connection, a certificate the client cannot trust), the exchange observed
// nothing about these claims. The transport chart judges that failure.
function judgeResponse(response, list, state, claims, ok, observation) {
  if (response && typeof response.status !== 'number' && typeof response.code === 'string')
    return verdict(list, state, claims, 'not-observable', 'no response to judge (' + response.code + ': ' + response.error + ')');
  return judge(list, state, claims, ok, observation);
}
// The same for a request through server-grant: a user agent that got no
// response from the target observed nothing.
function judgeGrant(grant, list, state, claims, ok, observation) {
  if (grant && grant.ok && !grant.result.navigated && /^no response/.test(grant.result.reason || ''))
    return verdict(list, state, claims, 'not-observable', 'the user agent got no response (' + grant.result.reason + ')');
  return judge(list, state, claims, ok, observation);
}
function notClaimed(list, state, claims, feature) {
  return verdict(list, state, claims, 'not-claimed', 'the target does not claim ' + feature);
}

// Registration metadata as a target that does or does not claim localized
// metadata keeps it: without the feature, members with a language tag
// (client_name#fr) may be ignored (RFC 7591 2.2), so they are not expected back.
function asOffered(metadata, target) {
  if (claimed(target, 'localized-metadata')) return metadata;
  var out = {};
  for (var name in metadata) if (name.indexOf('#') < 0) out[name] = metadata[name];
  return out;
}
function claimed(target, feature) {
  return Array.isArray(target.features) && target.features.indexOf(feature) >= 0;
}
function hasRole(target, role) {
  return Array.isArray(target.roles) && target.roles.indexOf(role) >= 0;
}

// --- URLs ---------------------------------------------------------------
function parseURL(text) {
  var match = /^([a-zA-Z][a-zA-Z0-9+.-]*):\/\/([^\/?#@]*@)?(\[[^\]]+\]|[^\/?#:]*)(?::(\d+))?([^?#]*)(\?[^#]*)?(#.*)?$/.exec(String(text || ''));
  if (!match) return null;
  var scheme = match[1].toLowerCase();
  var port = match[4] ? Number(match[4]) : (scheme === 'https' ? 443 : scheme === 'http' ? 80 : null);
  return {
    scheme: scheme, userinfo: match[2] ? match[2].slice(0, -1) : '', host: match[3].toLowerCase(), port: port,
    explicitPort: match[4] || '', path: match[5] || '', query: match[6] ? match[6].slice(1) : null,
    fragment: match[7] ? match[7].slice(1) : null,
    origin: scheme + '://' + match[3].toLowerCase() + (match[4] ? ':' + match[4] : ''),
  };
}
function isHTTPS(text) {
  var url = parseURL(text);
  return !!url && url.scheme === 'https' && url.host.length > 0;
}
function decode(text) {
  try { return decodeURIComponent(String(text).replace(/\+/g, ' ')); } catch (error) { return null; }
}
function encode(text) {
  return encodeURIComponent(String(text)).replace(/%20/g, '+');
}
// Parameters of a query or fragment string: name -> list of values.
function parameters(text) {
  var result = {};
  if (!text) return result;
  var parts = String(text).split('&');
  for (var index = 0; index < parts.length; index++) {
    if (!parts[index]) continue;
    var at = parts[index].indexOf('=');
    var name = decode(at < 0 ? parts[index] : parts[index].slice(0, at));
    var value = decode(at < 0 ? '' : parts[index].slice(at + 1));
    if (name === null) continue;
    (result[name] = result[name] || []).push(value);
  }
  return result;
}
function single(values, name) {
  var list = values[name];
  return list && list.length === 1 ? list[0] : undefined;
}
function withQuery(base, values) {
  var parts = [];
  for (var name in values) if (values[name] !== undefined && values[name] !== null) parts.push(encode(name) + '=' + encode(values[name]));
  return base + (base.indexOf('?') >= 0 ? '&' : '?') + parts.join('&');
}
function hostPort(text) {
  var url = parseURL(text);
  return url ? {host: url.host.replace(/^\[|\]$/g, ''), port: url.port} : null;
}

// --- HTTP responses -----------------------------------------------------
function header(response, name) {
  return response && response.headers ? response.headers[name.toLowerCase()] : undefined;
}
function noStore(response) {
  var value = header(response, 'cache-control');
  return typeof value === 'string' && /(^|,)\s*no-store\s*(,|$)/i.test(value);
}
function isJSON(response) {
  var type = header(response, 'content-type') || '';
  return /^application\/([a-z0-9.+-]*\+)?json\s*(;|$)/i.test(type) && response.json !== undefined;
}
function jsonObject(response) {
  return response && response.json && typeof response.json === 'object' && !Array.isArray(response.json) ? response.json : null;
}
function errorCode(response) {
  var body = jsonObject(response);
  return body && typeof body.error === 'string' ? body.error : undefined;
}
function describe(response) {
  if (!response) return 'no response';
  if (response.error !== undefined && response.status === undefined) return 'no response (' + response.code + ': ' + response.error + ')';
  var body = jsonObject(response);
  var summary = body ? JSON.stringify(redacted(body)) : String(response.body || '').slice(0, 120);
  if (summary.length > 240) summary = summary.slice(0, 240) + '...';
  return 'HTTP ' + response.status + (header(response, 'location') ? ' to ' + header(response, 'location') : '') + ' ' + summary;
}

// Credentials never go into an observation: their values are replaced by
// their length.
function redacted(document) {
  var secret = ['access_token', 'refresh_token', 'id_token', 'client_secret', 'code', 'registration_access_token'];
  var copy = {};
  for (var name in document) {
    var value = document[name];
    if (secret.indexOf(name) >= 0 && typeof value === 'string') copy[name] = '(' + value.length + ' characters)';
    else if (secret.indexOf(name) >= 0 && Array.isArray(value)) copy[name] = value.map(function (item) { return '(' + String(item).length + ' characters)'; });
    else copy[name] = value;
  }
  return copy;
}

// A Bearer challenge (RFC 6750 3): its auth-params, or null when the header
// carries no Bearer challenge. Repeated parameters are kept as lists.
function bearerChallenge(value) {
  if (typeof value !== 'string') return null;
  var match = /(^|,)\s*Bearer(\s+|$)/i.exec(value);
  if (!match) return null;
  var rest = value.slice(match.index + match[0].length);
  var result = {_count: {}};
  var pattern = /\s*([A-Za-z0-9_-]+)\s*=\s*("((?:[^"\\]|\\.)*)"|[^\s,]+)\s*(,|$)/y;
  var found;
  while ((found = pattern.exec(rest))) {
    var name = found[1].toLowerCase();
    var text = found[3] !== undefined ? found[3].replace(/\\(.)/g, '$1') : found[2];
    result._count[name] = (result._count[name] || 0) + 1;
    if (!(name in result)) result[name] = text;
    if (pattern.lastIndex >= rest.length) break;
  }
  return result;
}

// --- JSON documents -----------------------------------------------------
function emptyArrays(document) {
  var names = [];
  for (var name in document) if (Array.isArray(document[name]) && document[name].length === 0) names.push(name);
  return names;
}
function stringArray(value) {
  if (!Array.isArray(value) || value.length === 0) return false;
  for (var index = 0; index < value.length; index++) if (typeof value[index] !== 'string') return false;
  return true;
}
function contains(list, value) {
  return Array.isArray(list) && list.indexOf(value) >= 0;
}
function audienceIncludes(aud, value) {
  return aud === value || (Array.isArray(aud) && aud.indexOf(value) >= 0);
}
// JWK set: public keys only (no private members), each with a kty.
function privateMembers(jwks) {
  var found = [];
  var keys = jwks && Array.isArray(jwks.keys) ? jwks.keys : [];
  var secret = ['d', 'p', 'q', 'dp', 'dq', 'qi', 'oth', 'k'];
  for (var index = 0; index < keys.length; index++)
    for (var member = 0; member < secret.length; member++)
      if (secret[member] in keys[index]) found.push((keys[index].kid || index) + '.' + secret[member]);
  return found;
}

// The endpoint URLs a metadata document publishes.
function endpointURLs(document) {
  var names = ['authorization_endpoint', 'token_endpoint', 'registration_endpoint', 'jwks_uri', 'revocation_endpoint',
    'introspection_endpoint', 'userinfo_endpoint', 'end_session_endpoint', 'pushed_authorization_request_endpoint',
    'device_authorization_endpoint'];
  var result = {};
  for (var index = 0; index < names.length; index++) if (document && typeof document[names[index]] === 'string') result[names[index]] = document[names[index]];
  return result;
}
function nonHTTPS(urls) {
  var bad = [];
  for (var name in urls) if (!isHTTPS(urls[name])) bad.push(name + '=' + urls[name]);
  return bad;
}

// A JWT's parts without verifying (the crypto probe verifies).
function base64urlJSON(part) {
  var alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
  var bits = 0, value = 0, bytes = [];
  for (var index = 0; index < part.length; index++) {
    var digit = alphabet.indexOf(part.charAt(index));
    if (digit < 0) return null;
    value = (value << 6) | digit; bits += 6;
    if (bits >= 8) { bits -= 8; bytes.push((value >> bits) & 255); }
  }
  var text = '';
  for (var at = 0; at < bytes.length; at++) text += '%' + ('0' + bytes[at].toString(16)).slice(-2);
  try { return JSON.parse(decodeURIComponent(text)); } catch (error) { return null; }
}
function jwtParts(token) {
  var parts = typeof token === 'string' ? token.split('.') : [];
  if (parts.length !== 3) return null;
  var header = base64urlJSON(parts[0]), payload = base64urlJSON(parts[1]);
  return header && payload ? {header: header, payload: payload} : null;
}

// The client authentication a registered client uses at the token endpoint,
// as http.request fields.
function clientAuthentication(client, form) {
  var copy = {};
  for (var name in form) copy[name] = form[name];
  if (client.token_endpoint_auth_method === 'client_secret_basic') return {form: copy, basic: {username: client.client_id, password: client.client_secret}};
  copy.client_id = client.client_id;
  if (client.token_endpoint_auth_method === 'client_secret_post') copy.client_secret = client.client_secret;
  return {form: copy};
}
// A token request whose code parameter appears twice (an http.request with
// a raw body, since a form cannot repeat a name).
function duplicateTokenRequest(url, client) {
  var authentication = clientAuthentication(client, {grant_type: 'authorization_code', redirect_uri: client.redirect_uri, code_verifier: 'verifier-duplicate-verifier-verifier-duplicate-verifier'});
  var parts = [];
  for (var name in authentication.form) parts.push(encode(name) + '=' + encode(authentication.form[name]));
  parts.push('code=verifier-first-code', 'code=verifier-second-code');
  var request = {url: url, method: 'POST', body: parts.join('&'), headers: {accept: 'application/json', 'content-type': 'application/x-www-form-urlencoded'}};
  if (authentication.basic) request.basic = authentication.basic;
  return request;
}
function tokenRequest(url, client, form) {
  var authentication = clientAuthentication(client, form);
  var request = {url: url, method: 'POST', form: authentication.form, headers: {accept: 'application/json'}};
  if (authentication.basic) request.basic = authentication.basic;
  return request;
}

// --- server-authorization ---------------------------------------------
// The scope of the verifier's requests: the resource's (else openid), and
// the scope that asks for refresh tokens when the target names one.
function scopeOf(target) { return [target.scopes.resource || target.scopes.openid, target.scopes.refresh].filter(function (value) { return value; }).join(' '); }
function resourceOf(target) { return target.resources.length ? {resource: target.resources[0]} : {}; }
function merge(a, b) { var out = {}; for (var n in a) out[n] = a[n]; for (var m in b) out[m] = b[m]; return out; }
// Where the user agent ended: a code for the client, an error for the
// client, or the target's own page.
function outcome(grant) {
  if (!grant || !grant.ok) return 'no result';
  var result = grant.result;
  if (!result.navigated) return 'stayed at the target (' + result.reason + (result.status ? ', HTTP ' + result.status : '') + ')';
  var callback = result.callback;
  return 'navigated to ' + callback.destination + ' with ' + JSON.stringify(redacted(callback.parameters));
}
// Pages the target showed (200) on the way, and those of them that a
// frame could embed (neither X-Frame-Options nor CSP frame-ancestors).
function shownPages(pages) { return pages.filter(function (page) { return page.status === 200 && page.headers; }); }
function unframed(pages) {
  return pages.filter(function (page) {
    var options = page.headers['x-frame-options'] || '', policy = page.headers['content-security-policy'] || '';
    return !/^\s*(deny|sameorigin)\s*$/i.test(options) && !/frame-ancestors\s+('none'|'self')/i.test(policy);
  }).map(function (page) { return page.url.replace(/\?.*$/, ''); });
}
function codeIssued(grant) { return !!(grant && grant.ok && grant.result.navigated && grant.result.callback.code); }
function errorFor(grant) { return grant && grant.ok && grant.result.navigated ? grant.result.callback.error : undefined; }
function reachedClient(grant, client) { return !!(grant && grant.ok && grant.result.navigated && grant.result.callback.destination === client.redirect_uri.replace(/[?#].*$/, '')); }

// --- server-grant ---------------------------------------------
function requestParameters(client, scope, state, pkce, verifier, challenge, extra) {
  var values = {response_type: 'code', client_id: client.client_id, redirect_uri: client.redirect_uri, scope: scope || undefined, state: state};
  if (pkce === 'S256') { values.code_challenge = challenge; values.code_challenge_method = 'S256'; }
  if (pkce === 'plain') { values.code_challenge = verifier; values.code_challenge_method = 'plain'; }
  // OpenID Connect Core 11: a request for offline_access carries prompt=consent.
  if (/(^| )offline_access( |$)/.test(scope || '')) values.prompt = 'consent';
  for (var name in extra) values[name] = extra[name] === null ? undefined : extra[name];
  return values;
}
function callback(navigated) {
  var url = parseURL(navigated.url);
  var values = navigated.method === 'POST' || navigated.method === 'MESSAGE' ? (function (form) { var out = {}; for (var n in form) out[n] = [form[n]]; return out; })(navigated.form || {})
    : url && url.query !== null && url.query !== '' ? parameters(url.query) : parameters(url && url.fragment);
  return {
    destination: navigated.method === 'MESSAGE' ? navigated.url : url ? url.origin + url.path : navigated.url, url: navigated.url, method: navigated.method, parameters: values,
    code: single(values, 'code'), state: single(values, 'state'), iss: single(values, 'iss'), error: single(values, 'error'),
    repeated: Object.keys(values).filter(function (name) { return values[name].length > 1; }),
  };
}

// --- server-registration ---------------------------------------------
// What the verifier registers: the code flow, its redirect URI, every
// scope the descriptor lets it use.
function metadataFor(target, method, redirect, name) {
  var scopes = [];
  for (var purpose in target.scopes) scopes.push(target.scopes[purpose]);
  var metadata = {client_name: name, redirect_uris: [redirect], grant_types: ['authorization_code', 'refresh_token'], response_types: ['code'], token_endpoint_auth_method: method};
  if (scopes.length) metadata.scope = scopes.join(' ');
  return metadata;
}
function registered(response, method, redirect) {
  var body = jsonObject(response);
  return body ? {client_id: body.client_id, client_secret: body.client_secret, token_endpoint_auth_method: body.token_endpoint_auth_method || method, redirect_uri: redirect, scope: body.scope, registration: body} : null;
}

// --- server-resource ---------------------------------------------
// An MCP JSON-RPC ping: the call the verifier makes at a protected resource.
function rpcPing(id) { return {jsonrpc: '2.0', id: id, method: 'ping'}; }

// --- server-openid -----------------------------------------------
// The scope of an authentication request: openid, and the resource's scope
// when the target is also a protected resource.
function openidScope(target) { return [target.scopes.openid || 'openid', target.scopes.resource, target.scopes.refresh].filter(function (value) { return value; }).join(' '); }
// The hash an at_hash or c_hash uses: the one of the ID token's alg.
function hashFor(alg) { return /384$/.test(alg || '') ? 'SHA-384' : /512$|^EdDSA$/.test(alg || '') ? 'SHA-512' : 'SHA-256'; }

// --- feature charts ------------------------------------------------
// A registration request with this metadata (the verifier's redirect URI and
// code flow unless the metadata says otherwise).
// The redirect URI the verifier registers its clients with: the one the run
// gives (context.redirectURI: the descriptor's <v:address purpose="redirect-uri">
// or what the sign-in binding names), so a person's browser can come back from
// a sign-in; https://verifier.example/callback (a host that does not exist) only
// where none is given, as in this project's tests, whose bindings never follow it.
function redirectURIOf(target, context) {
  if (context && typeof context.redirectURI === 'string' && context.redirectURI) return context.redirectURI;
  if (target && target.addresses && typeof target.addresses['redirect-uri'] === 'string') return target.addresses['redirect-uri'];
  return 'https://verifier.example/callback';
}
function registration(context, metadata) {
  var body = {client_name: 'Verifier feature client', redirect_uris: [redirectURIOf(null, context)], grant_types: ['authorization_code', 'refresh_token'], response_types: ['code'], token_endpoint_auth_method: 'client_secret_basic'};
  for (var name in metadata) { if (metadata[name] === null) delete body[name]; else body[name] = metadata[name]; }
  return {label: 'register', url: context.metadata.registration_endpoint, method: 'POST', json: body, headers: {accept: 'application/json'}};
}
// The client a registration response describes, as the other helpers use it.
function clientOf(response) {
  var body = jsonObject(response);
  if (!body || typeof body.client_id !== 'string') return null;
  return {client_id: body.client_id, client_secret: body.client_secret, token_endpoint_auth_method: body.token_endpoint_auth_method || 'client_secret_basic',
    redirect_uri: (body.redirect_uris || ['https://verifier.example/callback'])[0], scope: body.scope, registration: body};
}
function registered201(response) { return (response.status === 201 || response.status === 200) && clientOf(response) !== null; }
// A JWT's payload (no verification: the crypto probe verifies).
function payloadOf(token) { var parts = jwtParts(token); return parts ? parts.payload : null; }
function headerOf(token) { var parts = jwtParts(token); return parts ? parts.header : null; }
function isJWE(token) { return typeof token === 'string' && token.split('.').length === 5; }
// Client authentication with a JWT assertion (RFC 7523) for a token or
// revocation request: form fields without the assertion, which the chart signs.
function assertionClaims(client, audience, jti, now, lifetime) {
  return {iss: client.client_id, sub: client.client_id, aud: audience, jti: jti, iat: now, exp: now + (lifetime || 120)};
}
function assertionRequest(url, client, form, assertion) {
  var copy = {};
  for (var name in form) copy[name] = form[name];
  copy.client_id = client.client_id;
  copy.client_assertion_type = 'urn:ietf:params:oauth:client-assertion-type:jwt-bearer';
  copy.client_assertion = assertion;
  return {url: url, method: 'POST', form: copy, headers: {accept: 'application/json'}};
}
// A DPoP proof's claims (RFC 9449 4.2).
function dpopClaims(method, url, jti, now) { return {htm: method, htu: url.replace(/[?#].*$/, ''), jti: jti, iat: now}; }
// Members of a signed metadata JWT whose values differ from the document's.
function signedValuesMatch(payload, document) {
  var differ = [];
  for (var name in payload) {
    if (name === 'iss' || name === 'iat' || name === 'exp' || name === 'nbf' || name === 'jti') continue;
    if (JSON.stringify(payload[name]) !== JSON.stringify(document[name])) differ.push(name);
  }
  return differ;
}
// The public members of a JWK (for a DPoP proof's header).
function publicOf(jwk) {
  var out = {};
  var names = {RSA: ['kty', 'n', 'e'], EC: ['kty', 'crv', 'x', 'y'], OKP: ['kty', 'crv', 'x']}[jwk.kty] || ['kty'];
  for (var index = 0; index < names.length; index++) out[names[index]] = jwk[names[index]];
  return out;
}
// A request object's claims (OpenID Connect Core 6.1): the authorization
// request inside, for this client and issuer.
function requestObject(client, issuer, now, extra) {
  var claims = {iss: client.client_id, aud: issuer, iat: now, exp: now + 300, response_type: 'code', client_id: client.client_id, redirect_uri: client.redirect_uri, scope: 'openid'};
  for (var name in extra) claims[name] = extra[name];
  return claims;
}
function unsignedJWT(claims) {
  return base64urlText(JSON.stringify({alg: 'none'})) + '.' + base64urlText(JSON.stringify(claims)) + '.';
}
function base64urlText(text) {
  var bytes = unescape(encodeURIComponent(text)), alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_', out = '';
  for (var index = 0; index < bytes.length; index += 3) {
    var a = bytes.charCodeAt(index), b = bytes.charCodeAt(index + 1), c = bytes.charCodeAt(index + 2);
    out += alphabet[a >> 2] + alphabet[((a & 3) << 4) | (isNaN(b) ? 0 : b >> 4)];
    if (!isNaN(b)) out += alphabet[((b & 15) << 2) | (isNaN(c) ? 0 : c >> 6)];
    if (!isNaN(c)) out += alphabet[c & 63];
  }
  return out;
}
// The provider's public encryption key from its JWK set.
function encryptionKey(jwks) {
  var keys = jwks && Array.isArray(jwks.keys) ? jwks.keys : [];
  for (var index = 0; index < keys.length; index++) if (keys[index].kty === 'RSA' && (keys[index].use === 'enc' || /^RSA-OAEP/.test(keys[index].alg || ''))) return keys[index];
  return null;
}
// An OAuth error response's members within their character sets (OAuth 2.1
// 3.2.4, 4.1.2.1): '' when they are, else what is wrong.
function errorShape(response) {
  var body = jsonObject(response);
  if (!body || typeof body.error !== 'string') return 'no error member';
  var printable = /^[\x20-\x21\x23-\x5B\x5D-\x7E]+$/;
  if (!printable.test(body.error)) return 'error outside its character set';
  if (body.error_description !== undefined && (typeof body.error_description !== 'string' || !printable.test(body.error_description))) return 'error_description outside its character set';
  if (body.error_uri !== undefined && (typeof body.error_uri !== 'string' || !/^[a-z][a-z0-9+.-]*:\S+$/i.test(body.error_uri) || !/^[\x21\x23-\x5B\x5D-\x7E]+$/.test(body.error_uri))) return 'error_uri not an absolute URI';
  return '';
}
// Credentials long enough to hold 128 bits (22 base64url characters at least)
// and different between two grants: '' when they are.
function credentialStrength(first, second) {
  if (!first) return 'no tokens';
  var names = ['access_token', 'refresh_token'];
  for (var index = 0; index < names.length; index++) {
    var value = first[names[index]];
    if (value === undefined) continue;
    if (typeof value !== 'string' || value.length < 22) return names[index] + ' of ' + String(value).length + ' characters';
    if (second && second[names[index]] === value) return names[index] + ' repeated between grants';
  }
  return '';
}
// A token response's cookies: none holds a token, and each is Secure (never
// sent in the clear). '' when so.
function cookieLeak(response) {
  var body = jsonObject(response) || {}, cookies = response && response.cookies || [];
  for (var index = 0; index < cookies.length; index++) {
    var cookie = cookies[index];
    if (!/;\s*secure\s*(;|$)/i.test(cookie)) return 'a cookie without Secure: ' + cookie.split('=')[0];
    var names = ['access_token', 'refresh_token', 'id_token'];
    for (var at = 0; at < names.length; at++) if (typeof body[names[at]] === 'string' && cookie.indexOf(body[names[at]]) >= 0) return 'a cookie holds the ' + names[at];
  }
  return '';
}
// The token with one character of its payload changed (a JWT keeps its
// shape; an opaque token is changed at its end).
function tamperedToken(token) {
  var parts = String(token).split('.');
  var flip = function (text) { var at = Math.floor(text.length / 2); return text.slice(0, at) + (text.charAt(at) === 'A' ? 'B' : 'A') + text.slice(at + 1); };
  if (parts.length === 3) return parts[0] + '.' + flip(parts[1]) + '.' + parts[2];
  return flip(String(token));
}
// The standard claims (OpenID Connect Core 5.1) a UserInfo response carries,
// each of its defined type: '' when so, else the first that is not.
function standardClaimTypes(claims) {
  var strings = ['name', 'given_name', 'family_name', 'middle_name', 'nickname', 'preferred_username', 'profile', 'picture', 'website', 'email', 'gender', 'birthdate', 'zoneinfo', 'locale', 'phone_number'];
  for (var name in claims) {
    var base = name.split('#')[0], value = claims[name];
    if (strings.indexOf(base) >= 0 && typeof value !== 'string') return name + ' is not a string';
    if ((base === 'email_verified' || base === 'phone_number_verified') && typeof value !== 'boolean') return name + ' is not a boolean';
    if (base === 'updated_at' && typeof value !== 'number') return name + ' is not a number';
    if (base === 'address') {
      if (!value || typeof value !== 'object' || Array.isArray(value)) return 'address is not an object';
      for (var member in value) if (typeof value[member] !== 'string') return 'address.' + member + ' is not a string';
    }
  }
  return '';
}
// A metadata member of its defined kind: 'absent', 'ok' or what is wrong.
// Kinds: strings (a non-empty array of strings), https (an https URL), url (an
// absolute URL), boolean, algs (an array of JWS alg names without none).
function memberKind(document, member, kind) {
  if (!document || !(member in document)) return 'absent';
  var value = document[member];
  if (kind === 'strings' || kind === 'algs') {
    if (!stringArray(value)) return member + ' is not a non-empty array of strings';
    if (kind === 'algs' && value.indexOf('none') >= 0) return member + ' lists none';
    return 'ok';
  }
  if (kind === 'https') return isHTTPS(value) ? 'ok' : member + ' is not an https URL';
  if (kind === 'url') return typeof value === 'string' && parseURL(value) !== null ? 'ok' : member + ' is not an absolute URL';
  if (kind === 'boolean') return typeof value === 'boolean' ? 'ok' : member + ' is not a boolean';
  return 'unknown kind ' + kind;
}
// Members of a registration request that come back as registered (RFC 7591
// 3.2.1): '' when each is returned with its value.
function echoed(sent, returned) {
  if (!returned) return 'no registration response';
  for (var name in sent) {
    if (name === 'jwks' || name === 'software_statement') continue;
    if (JSON.stringify(sent[name]) !== JSON.stringify(returned[name])) return name + ' came back as ' + JSON.stringify(returned[name]);
  }
  return '';
}
function fullMetadata() {
  return {client_name: 'Verifier full client', 'client_name#fr': 'Client complet du vérificateur', client_uri: 'https://verifier.example/', logo_uri: 'https://verifier.example/logo.png',
    policy_uri: 'https://verifier.example/policy', tos_uri: 'https://verifier.example/terms', contacts: ['verifier@example.com']};
}
