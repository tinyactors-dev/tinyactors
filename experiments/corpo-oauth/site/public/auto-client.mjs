// An MCP client written for the public verifier host's own proof: before a
// person points Claude at the client verifier, this client goes through the
// same public URL, over the internet path (exe.dev's proxy, the front, the
// verifier's listeners), and approves at the consent page as a person would.
// It is the client-driver binding (urn:verify:client-driver) of
// site/public/client-run.mjs --driver auto.
//
// It follows the MCP authorization specification (2025-11-25) as a careful
// client would: the 401's resource_metadata (RFC 9728 5.1), its resource
// checked against the server's URL; the authorization server's metadata at
// the RFC 8414 URL, then OpenID's (path insertion, then appending), its issuer
// checked; S256 required; a pre-registered client first, then a Client ID
// Metadata Document when the server supports them, then Dynamic Client
// Registration; the challenge's scope; PKCE, state and the resource; the
// authorization response's state and iss checked; the token in the
// Authorization header only; a refresh on 401 invalid_token, a new
// authorization with the union of scopes on 403 insufficient_scope.
import {randomBytes, createHash} from 'node:crypto';

const b64url = buffer => Buffer.from(buffer).toString('base64url');
const canonical = url => { const parsed = new URL(url); parsed.hash = ''; return (parsed.protocol + '//' + parsed.host.toLowerCase() + parsed.pathname.replace(/\/$/, '') + parsed.search); };
function challengeOf(header) {
  const out = {};
  for (const match of String(header || '').matchAll(/([a-zA-Z_]+)="([^"]*)"/g)) if (!(match[1] in out)) out[match[1]] = match[2];
  return out;
}

export function autoClient({origin, log = () => {}, fetch = globalThis.fetch}) {
  const redirectURI = origin + '/pilot/verifier-auto/callback';
  const documentURL = origin + '/pilot/verifier-auto/client.json';
  let session = null, manualClient = null, lastFlow = null;

  const fetchJSON = async (url, init = {}) => {
    const response = await fetch(url, {redirect: 'manual', ...init, headers: {accept: 'application/json', ...(init.headers || {})}});
    const text = await response.text();
    let json = null;
    try { json = JSON.parse(text); } catch { /* not JSON */ }
    return {status: response.status, headers: response.headers, text, json};
  };
  const rpc = (id, method, params) => JSON.stringify({jsonrpc: '2.0', ...(id === null ? {} : {id}), method, ...(params ? {params} : {})});

  async function discover(resource, wwwAuthenticate) {
    const challenge = challengeOf(wwwAuthenticate);
    const prmURL = challenge.resource_metadata || new URL('/.well-known/oauth-protected-resource' + new URL(resource).pathname, resource).href;
    const prm = await fetchJSON(prmURL);
    if (prm.status !== 200 || !prm.json) throw Error('protected resource metadata: HTTP ' + prm.status);
    if (canonical(prm.json.resource) !== canonical(resource)) throw Error('the protected resource metadata is for another resource: ' + prm.json.resource);
    const issuer = prm.json.authorization_servers?.[0];
    if (!issuer) throw Error('no authorization server in the protected resource metadata');
    const parsed = new URL(issuer), path = parsed.pathname === '/' ? '' : parsed.pathname.replace(/\/$/, '');
    const candidates = path
      ? [parsed.origin + '/.well-known/oauth-authorization-server' + path, parsed.origin + '/.well-known/openid-configuration' + path, parsed.origin + path + '/.well-known/openid-configuration']
      : [parsed.origin + '/.well-known/oauth-authorization-server', parsed.origin + '/.well-known/openid-configuration'];
    let metadata = null;
    for (const candidate of candidates) {
      const reply = await fetchJSON(candidate);
      if (reply.status === 200 && reply.json) { metadata = reply.json; break; }
    }
    if (!metadata) throw Error('no authorization server metadata for ' + issuer);
    if (metadata.issuer !== issuer) throw Error('the metadata\'s issuer ' + metadata.issuer + ' is not ' + issuer);
    if (!metadata.code_challenge_methods_supported?.includes('S256')) throw Error('the authorization server does not list S256');
    return {issuer, metadata, prm: prm.json, scope: challenge.scope !== undefined ? challenge.scope : (prm.json.scopes_supported || []).join(' ')};
  }

  async function clientFor({issuer, metadata}, parameters) {
    const preregistered = parameters.preregistered?.[issuer];
    if (preregistered?.client_id) return {client_id: preregistered.client_id, how: 'pre-registered'};
    if (manualClient) return {...manualClient, how: 'entered by the person'};
    if (metadata.client_id_metadata_document_supported) return {client_id: documentURL, how: 'metadata document'};
    if (!metadata.registration_endpoint) throw Object.assign(Error('no way to register with ' + issuer + ': no registration endpoint, no Client ID Metadata Documents'), {needsClient: true});
    const reply = await fetchJSON(metadata.registration_endpoint, {method: 'POST', headers: {'content-type': 'application/json'},
      body: JSON.stringify({redirect_uris: [redirectURI], grant_types: ['authorization_code', 'refresh_token'], response_types: ['code'], token_endpoint_auth_method: 'none', client_name: 'Verifier proof client (test)', application_type: 'web'})});
    if (![200, 201].includes(reply.status) || !reply.json?.client_id) throw Error('registration: HTTP ' + reply.status);
    return {client_id: reply.json.client_id, how: 'registered'};
  }

  // The person at the consent page: approves.
  async function authorize({metadata, issuer}, client, scope, resource) {
    const verifier = b64url(randomBytes(32)), state = b64url(randomBytes(32));
    const challenge = b64url(createHash('sha256').update(verifier).digest());
    const url = new URL(metadata.authorization_endpoint);
    for (const [key, value] of Object.entries({response_type: 'code', client_id: client.client_id, redirect_uri: redirectURI, scope, state, code_challenge: challenge, code_challenge_method: 'S256', resource})) if (value) url.searchParams.set(key, value);
    let response = await fetch(url, {redirect: 'manual', headers: {accept: 'text/html'}});
    if (response.status === 200) {
      const html = await response.text();
      const action = /<form method="post" action="([^"]+)"/.exec(html)?.[1], nonce = /name="nonce" value="([^"]+)"/.exec(html)?.[1];
      if (!action || !nonce) throw Error('the authorization endpoint showed a page without a consent form');
      response = await fetch(new URL(action.replaceAll('&amp;', '&'), url), {method: 'POST', redirect: 'manual', headers: {'content-type': 'application/x-www-form-urlencoded'}, body: new URLSearchParams({nonce, decision: 'approve'}).toString()});
    }
    const location = response.headers.get('location');
    if (!location || !location.startsWith(redirectURI)) throw Error('the authorization endpoint answered HTTP ' + response.status + (location ? ' to another place' : ''));
    const params = new URL(location).searchParams;
    if (params.get('error')) throw Error('authorization error ' + params.get('error'));
    if (params.get('state') !== state) throw Error('the authorization response\'s state is not the request\'s');
    if ((metadata.authorization_response_iss_parameter_supported || params.has('iss')) && params.get('iss') !== issuer) throw Error('the authorization response\'s iss is not the issuer (RFC 9207)');
    const form = {grant_type: 'authorization_code', code: params.get('code'), redirect_uri: redirectURI, code_verifier: verifier, client_id: client.client_id, resource};
    const token = await fetchJSON(metadata.token_endpoint, {method: 'POST', headers: {'content-type': 'application/x-www-form-urlencoded'}, body: new URLSearchParams(form).toString()});
    if (token.status !== 200 || !token.json?.access_token) throw Error('token: HTTP ' + token.status + ' ' + String(token.json?.error || ''));
    if (String(token.json.token_type).toLowerCase() !== 'bearer') throw Error('token_type ' + token.json.token_type);
    return {...token.json, scope: token.json.scope || scope};
  }

  async function refresh() {
    const form = {grant_type: 'refresh_token', refresh_token: session.tokens.refresh_token, client_id: session.client.client_id, resource: session.resource};
    const reply = await fetchJSON(session.discovery.metadata.token_endpoint, {method: 'POST', headers: {'content-type': 'application/x-www-form-urlencoded'}, body: new URLSearchParams(form).toString()});
    if (reply.status !== 200 || !reply.json?.access_token) throw Error('refresh: HTTP ' + reply.status);
    session.tokens = {...session.tokens, ...reply.json};
  }

  // One MCP call with the token, refreshing or stepping up once each.
  async function call(id, method, params) {
    let tried = {refresh: false, stepUp: false};
    for (;;) {
      const response = await fetch(session.resource, {method: 'POST', redirect: 'manual', headers: {'content-type': 'application/json', accept: 'application/json, text/event-stream', authorization: 'Bearer ' + session.tokens.access_token}, body: rpc(id, method, params)});
      const text = await response.text();
      const challenge = challengeOf(response.headers.get('www-authenticate'));
      if (response.status === 401 && challenge.error === 'invalid_token' && session.tokens.refresh_token && !tried.refresh) { tried.refresh = true; await refresh(); continue; }
      // A new challenge may point at changed metadata (RFC 9728 5.3): discover again, then authorize.
      if (response.status === 401 && !tried.refresh) { tried.refresh = true; session.discovery = await discover(session.resource, response.headers.get('www-authenticate')); session.tokens = await authorize(session.discovery, session.client, session.tokens.scope, session.resource); continue; }
      if (response.status === 403 && challenge.error === 'insufficient_scope' && !tried.stepUp) {
        tried.stepUp = true;
        const scope = [...new Set([...String(session.tokens.scope || '').split(' '), ...String(challenge.scope || '').split(' ')].filter(Boolean))].join(' ');
        session.tokens = await authorize(session.discovery, session.client, scope, session.resource);
        continue;
      }
      return {status: response.status, text};
    }
  }

  async function startFlow(parameters) {
    const resource = canonical(parameters.resource);
    const first = await fetch(resource, {method: 'POST', redirect: 'manual', headers: {'content-type': 'application/json', accept: 'application/json, text/event-stream'}, body: rpc(1, 'initialize', {protocolVersion: '2025-11-25', capabilities: {}, clientInfo: {name: 'verifier-proof-client', version: '0.1.0'}})});
    await first.text();
    if (first.status !== 401) throw Error('the MCP server answered HTTP ' + first.status + ' without a token');
    const discovery = await discover(resource, first.headers.get('www-authenticate'));
    lastFlow = {discovery, resource, parameters};
    const client = await clientFor(discovery, parameters);
    const tokens = await authorize(discovery, client, discovery.scope, resource);
    session = {discovery, client, tokens, resource};
    for (const [id, method, params] of [[1, 'initialize', {protocolVersion: '2025-11-25', capabilities: {}, clientInfo: {name: 'verifier-proof-client', version: '0.1.0'}}], [null, 'notifications/initialized'], [2, 'tools/list']]) {
      const reply = await call(id, method, params);
      if (id !== null && reply.status !== 200) throw Error(method + ': HTTP ' + reply.status);
    }
    return callTool(parameters.tool || 'whoami');
  }
  async function callTool(tool) {
    const reply = await call(3, 'tools/call', {name: tool, arguments: {}});
    let body = reply.text;
    try { body = JSON.parse(reply.text); } catch { /* text */ }
    return [reply.status === 200, {status: reply.status, url: session.resource, body}];
  }

  return {
    async perform(event, command) {
      if (event !== 'client-driver.command') throw Error('client-driver: unknown request ' + event);
      const action = command.action, parameters = command.parameters || {};
      const reported = (ok, report) => ['client-driver.reported', {action, ok, report}];
      try {
        if (action === 'start-flow') { session = null; manualClient = null; const [ok, report] = await startFlow(parameters); return reported(ok, report); }
        if (action === 'enter-client-information') {
          manualClient = {client_id: parameters.client_id};
          if (!lastFlow) return reported(false, {status: 0, body: null, error: 'no flow to enter client information into'});
          session = null;
          const [ok, report] = await startFlow(lastFlow.parameters);
          return reported(ok, report);
        }
        if (action === 'call-resource') {
          if (!session) return reported(false, {status: 0, body: null, error: 'not connected'});
          const [ok, report] = await callTool(parameters.tool || 'whoami');
          return reported(ok, report);
        }
        return reported(false, {status: 0, body: null, error: 'this client offers no ' + action});
      } catch (error) {
        log('auto client: ' + action + ': ' + error.message);
        return reported(false, {status: 0, body: null, error: String(error.message || error).slice(0, 300)});
      }
    },
  };
}
