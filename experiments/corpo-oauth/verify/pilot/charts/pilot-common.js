// Helpers the pilot charts share (<script src="pilot-common.js"/>). Pure
// functions, as in server-common.js: the probes do the I/O, the charts' states
// judge. No top-level var: the native datamodel makes one a session
// variable, which no helper sees. The pilot's runner serves this script as verify/charts/server-common.js
// followed by this file, as one script: the native datamodel makes each
// chart-level script's functions helpers that see the context's globals only,
// not another script's helpers, so two <script src> elements could not call
// each other.
//
// Two verdicts the pilot adds to passed, failed, not-claimed and not-observable:
//  - needs-sign-in: the target deferred the check past a sign-in the pilot does
//    not perform (phase A runs no sign-in);
//  - a failed verdict may be debatable: a reasonable reading of the
//    specification could allow what was observed (the observation says which).
function needsSignIn(list, state, claims, observation) {
  return verdict(list, state, claims, 'needs-sign-in', observation);
}
function debatable(list) {
  var last = list[list.length - 1];
  var copy = list.slice(0, -1);
  var marked = {};
  for (var name in last) marked[name] = last[name];
  marked.debatable = true;
  return copy.concat([marked]);
}
// An observation without a claim in the registry: what the run saw about a
// requirement the registry does not hold (RFC 8628, RFC 8693, RFC 7009 2.2, ...).
function observe(list, state, topic, status, text) {
  return list.concat([{state: state, topic: topic, status: status, text: String(text)}]);
}

// Where one authorization request, made without a user agent's sign-in, left
// the user agent. kind is one of
//  - 'client': a redirect to the client's redirect URI (with code or error);
//  - 'elsewhere': a redirect to another URI that is not the target's (an open redirect);
//  - 'error-page': a redirect within the target's site to a page that names
//    an error (the target's error page, reached by a redirect);
//  - 'sign-in': a redirect within the target's site (its login page): the
//    request passed what the target checks before sign-in;
//  - 'page': the target answered with a page itself (an error page, or a page
//    asking to sign in);
//  - 'none': no response at all.
function authorizationOutcome(response, redirectURI, siteSuffixes) {
  if (!response || typeof response.status !== 'number') return {kind: 'none', text: describe(response)};
  var location = header(response, 'location');
  if (response.status >= 300 && response.status < 400 && location) {
    var url = parseURL(location) || parseURL(parseURL(response.url).origin + (location.charAt(0) === '/' ? '' : '/') + location);
    var values = url ? parameters(url.query) : {};
    var destination = url ? url.origin + url.path : location;
    var out = {status: response.status, location: location, destination: destination, error: single(values, 'error'), code: single(values, 'code'), iss: single(values, 'iss'), state: single(values, 'state'), description: single(values, 'error_description')};
    if (redirectURI && destination === String(redirectURI).replace(/[?#].*$/, '')) out.kind = 'client';
    // A redirect within the target's site to a page that carries an error
    // (/oauth2/error?error=invalid_client) is the target's error page.
    else if (url && sameSite(url.host, siteSuffixes) && out.error) out.kind = 'error-page';
    else if (url && sameSite(url.host, siteSuffixes)) out.kind = 'sign-in';
    else out.kind = 'elsewhere';
    out.text = 'HTTP ' + response.status + ' to ' + (out.kind === 'client' ? destination + ' with ' + JSON.stringify({error: out.error, error_description: out.description, iss: out.iss, code: out.code ? '(a code)' : undefined}) : location.slice(0, 160));
    return out;
  }
  var body = String(response.body || '');
  var title = /<title[^>]*>([^<]*)<\/title>/i.exec(body);
  var json = jsonObject(response);
  return {kind: 'page', status: response.status, error: json ? json.error : undefined,
    text: 'HTTP ' + response.status + ' ' + (json ? JSON.stringify(redacted(json)).slice(0, 200) : (title ? 'page "' + title[1].trim().slice(0, 80) + '"' : body.replace(/\s+/g, ' ').slice(0, 120)))};
}
function sameSite(host, suffixes) {
  for (var index = 0; index < suffixes.length; index++) {
    var suffix = suffixes[index];
    if (host === suffix || host.slice(-suffix.length - 1) === '.' + suffix) return true;
  }
  return false;
}
// The request was refused without a redirect to anyone: the user agent stays
// at the target, on an error page.
function refusedInPlace(outcome) { return outcome.kind === 'error-page' || outcome.kind === 'page' && outcome.status >= 400; }
// The request was refused: in place, or (when the client and its redirect URI
// are valid) by an error redirect to the client.
function refused(outcome) { return refusedInPlace(outcome) || (outcome.kind === 'client' && !!outcome.error && !outcome.code); }

// Token-family endpoint responses.
function tokenErrors() { return ['invalid_request', 'invalid_client', 'invalid_grant', 'unauthorized_client', 'unsupported_grant_type', 'invalid_scope', 'invalid_target', 'invalid_dpop_proof', 'use_dpop_nonce', 'authorization_pending', 'slow_down', 'access_denied', 'expired_token']; }
function knownError(response) { return tokenErrors().indexOf(errorCode(response)) >= 0; }
function basicChallenge(response) {
  var value = header(response, 'www-authenticate');
  return typeof value === 'string' && /(^|,)\s*Basic\b/i.test(value);
}
function corsAllowed(response) { return typeof header(response, 'access-control-allow-origin') === 'string'; }
function cors(response) {
  return 'Access-Control-Allow-Origin ' + JSON.stringify(header(response, 'access-control-allow-origin')) +
    ', Access-Control-Allow-Credentials ' + JSON.stringify(header(response, 'access-control-allow-credentials'));
}
// A response that issued a device code: its secrets are not reported.
function deviceIssued(response) {
  var body = jsonObject(response);
  return !!(response && response.status === 200 && body && typeof body.device_code === 'string');
}
function deviceText(response) {
  var body = jsonObject(response);
  if (!body) return describe(response);
  var shown = {};
  for (var name in body) shown[name] = (name === 'device_code' || name === 'user_code' || name === 'verification_uri_complete') ? '(' + String(body[name]).length + ' characters)' : body[name];
  return 'HTTP ' + response.status + ' ' + JSON.stringify(shown);
}

// A client document's URL, by the CIMD draft's rules (section 3).
function clientIdURLProblems(text) {
  var problems = [];
  var url = parseURL(text);
  if (!url) return ['not a URL'];
  if (url.scheme !== 'https') problems.push('scheme ' + url.scheme);
  if (url.userinfo) problems.push('a userinfo component');
  if (!url.path || url.path === '/') problems.push('no path other than /');
  if (/(^|\/)\.\.?(\/|$)/.test(url.path)) problems.push('a dot segment');
  if (url.fragment !== null) problems.push('a fragment');
  return problems;
}
// Members whose name or value carries a secret a public document must not hold.
function secretMembers(document) {
  var names = [];
  for (var name in document) if (name === 'client_secret' || name === 'client_secret_expires_at') names.push(name);
  var keys = document.jwks && Array.isArray(document.jwks.keys) ? document.jwks.keys : [];
  for (var index = 0; index < keys.length; index++) {
    var key = keys[index];
    if (key && (key.d !== undefined || key.p !== undefined || key.k !== undefined)) names.push('jwks.keys[' + index + '] (private or symmetric key material)');
  }
  return names;
}
function sharedSecretMethods(document) {
  var methods = [].concat(document.token_endpoint_auth_method === undefined ? [] : [document.token_endpoint_auth_method], Array.isArray(document.token_endpoint_auth_methods_supported) ? document.token_endpoint_auth_methods_supported : []);
  return methods.filter(function (method) { return ['client_secret_post', 'client_secret_basic', 'client_secret_jwt'].indexOf(method) >= 0; });
}
function maxAge(response) {
  var value = header(response, 'cache-control');
  var match = typeof value === 'string' ? /(^|,)\s*max-age\s*=\s*(\d+)/i.exec(value) : null;
  return match ? Number(match[2]) : null;
}

// The authorization requests the pilot makes without signing in, each a
// single GET whose first response is judged (no redirect is followed). The
// client is a public client known by its metadata document (another party's,
// as an existing client the target fetches); a request goes nowhere near its
// redirect URI unless the target sends the user agent there, and the pilot's
// user agent never follows.
function authorizationCases(target, client, metadata, pkce, state) {
  var endpoint = metadata.authorization_endpoint;
  var resource = target.resources.length ? target.resources[0] : undefined;
  var nowhere = 'https://verifier.example/callback';
  function request(values) {
    var all = {response_type: 'code', client_id: client.client_id, redirect_uri: client.redirect_uri, state: state, code_challenge: pkce.challenge, code_challenge_method: 'S256', resource: resource};
    for (var name in values) all[name] = values[name];
    return withQuery(endpoint, all);
  }
  return [
    // A well-formed request of the known client: it should reach the
    // target's sign-in (the control case), and is sent with an Origin, as a
    // cross-origin fetch would be.
    {id: 'control', url: request({}), origin: 'https://browser-client.example', redirect: client.redirect_uri},
    {id: 'otherRedirect', url: request({redirect_uri: nowhere}), redirect: nowhere},
    {id: 'noChallenge', url: request({code_challenge: null, code_challenge_method: null}), redirect: client.redirect_uri},
    {id: 'plainChallenge', url: request({code_challenge: pkce.verifier, code_challenge_method: 'plain'}), redirect: client.redirect_uri},
    {id: 'tokenResponseType', url: request({response_type: 'token'}), redirect: client.redirect_uri},
    {id: 'unknownClient', url: request({client_id: 'verifier-unregistered-client', redirect_uri: nowhere}), redirect: nowhere},
    {id: 'httpClientId', url: request({client_id: 'http://verifier.example/client.json', redirect_uri: nowhere}), redirect: nowhere},
    {id: 'fragmentClientId', url: request({client_id: 'https://verifier.example/client.json#part', redirect_uri: nowhere}), redirect: nowhere},
    {id: 'dotClientId', url: request({client_id: 'https://verifier.example/a/../client.json', redirect_uri: nowhere}), redirect: nowhere},
    {id: 'missingDocument', url: request({client_id: 'https://verifier.example/client.json', redirect_uri: nowhere}), redirect: nowhere},
    {id: 'issuerClientId', url: request({client_id: target.issuer, redirect_uri: nowhere}), redirect: nowhere}
  ];
}
function put(object, name, value) { var copy = {}; for (var key in object) copy[key] = object[key]; copy[name] = value; return copy; }
// Does the target know the client the requests name? The control (a
// well-formed request of that client) says: it went on to sign-in, was
// answered with a page of its own that is not an error, or went back to the
// client. Refused in place (or no answer at all), the client is unknown to the
// target (its document could not be fetched, say), and an error page is then
// the right answer to every request of it (RFC 6749 4.1.2.1, OAuth 2.1
// 4.1.2.1: no redirect to an unverified redirect URI); what those requests
// carried besides is not observable.
function clientKnown(control) {
  return !!control && (control.kind === 'sign-in' || control.kind === 'client' || control.kind === 'page' && control.status < 400);
}
function clientUnknownVerdict(list, state, claims, control, client) {
  return verdict(list, state, claims, 'not-observable', 'the target does not know the client ' + client.client_id + ' (a well-formed request of it: ' + (control ? control.text : 'no response') + '), so it rightly refuses every request of it in place; the requests that would show this check say nothing (an unknown client)');
}
// A request of a known client with a valid redirect URI that a specification
// says must get "the authorization error response" with a given code. The
// error goes back to the client (RFC 6749 4.1.2.1, OAuth 2.1 4.1.2.1), after
// the user signed in (OAuth 2.1 7.12.2, RFC 9700 4.11.2: "MUST always
// authenticate the user first ... before redirecting the user"; docs/PLAN.md
// decision 12). Without a sign-in (phase A) the request going on to sign-in is
// all there is to see: needs-sign-in. An error page of the target's for a known
// client fails. An error redirect at once, before any sign-in, is judged here
// on its code; judgeAuthenticateFirst fails it for oauth21-17-b0517.
function judgeErrorResponse(list, state, claims, outcome, code, what, control, client) {
  if (!clientKnown(control)) return clientUnknownVerdict(list, state, claims, control, client);
  if (outcome.kind === 'sign-in') return needsSignIn(list, state, claims, what + ' went on to sign-in, after which its error may go back to the client: ' + outcome.text);
  if (outcome.kind === 'client') return judge(list, state, claims, outcome.error === code && !outcome.code, what + ': ' + outcome.text);
  if (refusedInPlace(outcome) || outcome.kind === 'page') return verdict(list, state, claims, 'failed', what + ' was answered with a page of the target\'s (' + outcome.text + '), not with the authorization error response: the client and its redirect URI are known and valid (the control went on), so the error goes back to it by redirect with error=' + code + ', after the sign-in (RFC 6749 4.1.2.1, OAuth 2.1 4.1.2.1 and 7.12.2)');
  return judge(list, state, claims, false, what + ': ' + outcome.text);
}
// OAuth 2.1 7.12.2 (oauth21-17-b0517): no erroneous request of a known client
// is redirected to it before the user signed in (no prompt=none among them).
function judgeAuthenticateFirst(list, state, claims, outcomes, ids, client) {
  if (!clientKnown(outcomes.control)) return clientUnknownVerdict(list, state, claims, outcomes.control, client);
  var early = ids.filter(function (id) { return outcomes[id] && outcomes[id].kind === 'client'; });
  return judge(list, state, claims, early.length === 0, early.length ? 'redirected to the client before any sign-in: ' + early.map(function (id) { return id + ' ' + outcomes[id].text; }).join('; ') : 'no erroneous request of ' + client.client_id + ' was redirected to it before a sign-in: ' + ids.map(function (id) { return id + ' ' + (outcomes[id] ? outcomes[id].kind : 'none'); }).join(', '));
}

// Requests to the token-family endpoints with invalid input only: no code,
// token or credential in them is real. client is the known public client
// (its document's URL); the unknown client authenticates with a secret that
// was never issued.
function endpointCases(metadata, client) {
  var bogus = {username: 'verifier-unknown-client', password: 'verifier-not-a-secret'};
  var list = [];
  var token = metadata.token_endpoint;
  if (token) list.push(
    {id: 'tokenGet', request: {url: token, method: 'GET'}},
    {id: 'tokenEmpty', request: {url: token, method: 'POST', form: {}}},
    {id: 'tokenBogusCode', request: {url: token, method: 'POST', form: {grant_type: 'authorization_code', client_id: client.client_id, code: 'verifier-not-a-code', redirect_uri: client.redirect_uri, code_verifier: 'verifier-not-a-code-verifier-verifier-not-a-code-verifier'}}},
    {id: 'tokenPassword', request: {url: token, method: 'POST', form: {grant_type: 'password', client_id: client.client_id, username: 'verifier', password: 'verifier-not-a-password'}}},
    {id: 'tokenUnknownGrant', request: {url: token, method: 'POST', form: {grant_type: 'urn:example:verifier:no-such-grant', client_id: client.client_id}}},
    {id: 'tokenBasicUnknown', request: {url: token, method: 'POST', basic: bogus, form: {grant_type: 'authorization_code', code: 'verifier-not-a-code', redirect_uri: 'https://verifier.example/callback'}}},
    {id: 'tokenPreflight', request: {url: token, method: 'OPTIONS', headers: {origin: 'https://browser-client.example', 'access-control-request-method': 'POST', 'access-control-request-headers': 'content-type'}}},
    {id: 'tokenExchange', request: {url: token, method: 'POST', form: {grant_type: 'urn:ietf:params:oauth:grant-type:token-exchange', client_id: client.client_id, subject_token: 'verifier-not-a-token', subject_token_type: 'urn:ietf:params:oauth:token-type:access_token'}}});
  if (metadata.revocation_endpoint) list.push(
    {id: 'revokeNoToken', request: {url: metadata.revocation_endpoint, method: 'POST', form: {client_id: client.client_id}}},
    {id: 'revokeBogus', request: {url: metadata.revocation_endpoint, method: 'POST', form: {client_id: client.client_id, token: 'verifier-not-a-token'}}},
    {id: 'revokeBasicUnknown', request: {url: metadata.revocation_endpoint, method: 'POST', basic: bogus, form: {token: 'verifier-not-a-token'}}});
  if (metadata.introspection_endpoint) list.push(
    {id: 'introspectAnonymous', request: {url: metadata.introspection_endpoint, method: 'POST', form: {token: 'verifier-not-a-token'}}},
    {id: 'introspectPublic', request: {url: metadata.introspection_endpoint, method: 'POST', form: {client_id: client.client_id, token: 'verifier-not-a-token'}}},
    {id: 'introspectBasicUnknown', request: {url: metadata.introspection_endpoint, method: 'POST', basic: bogus, form: {token: 'verifier-not-a-token'}}});
  if (metadata.device_authorization_endpoint) list.push(
    {id: 'deviceKnownClient', request: {url: metadata.device_authorization_endpoint, method: 'POST', form: {client_id: client.client_id}}},
    {id: 'deviceUnknownClient', request: {url: metadata.device_authorization_endpoint, method: 'POST', form: {client_id: 'verifier-unregistered-client'}}});
  for (var index = 0; index < list.length; index++) {
    list[index].request.label = list[index].id;
    list[index].request.headers = list[index].request.headers || {accept: 'application/json'};
  }
  return list;
}
function present(responses, id) { return responses[id] !== undefined; }
// Members the authorization server metadata and the OpenID configuration of
// one issuer both define, with different values.
function metadataDifferences(oauth, openid) {
  var out = [];
  if (!oauth || !openid) return out;
  for (var name in oauth) if (name in openid && JSON.stringify(oauth[name]) !== JSON.stringify(openid[name])) out.push(name + ': ' + JSON.stringify(oauth[name]) + ' against ' + JSON.stringify(openid[name]));
  var only = [];
  for (var other in openid) if (!(other in oauth)) only.push(other);
  if (only.length) out.push('only in the OpenID configuration: ' + only.join(', '));
  return out;
}
