// oauth-verify init <issuer-url>: a target descriptor written from what the
// issuer's discovery metadata advertises, and nothing else.
//
// It fetches the authorization server metadata (RFC 8414, the well-known URI
// with the issuer's path inserted) and the OpenID configuration (OpenID
// Connect Discovery 1.0, 4), and, when the URL given is a protected resource
// (an MCP server), its protected resource metadata first (RFC 9728), which
// names the authorization server. Every request goes through the polite network
// (verify/pilot/network.mjs) with a budget of a few requests. The descriptor
// declares <v:conduct kind="production">: the verifier treats the target as
// someone else's service until a person who runs it says otherwise.
import {writeFileSync} from 'node:fs';
import {PoliteNetwork} from './pilot/network.mjs';

const has = (list, value) => Array.isArray(list) && list.includes(value);

function wellKnown(base, name) {
  const url = new URL(base);
  return url.origin + '/.well-known/' + name + url.pathname.replace(/\/$/, '');
}

async function getJSON(network, label, url) {
  const [kind, data] = await network.request({label, url, method: 'GET', headers: {accept: 'application/json'}});
  if (kind !== 'http.response' || data.status !== 200) return null;
  try { const value = JSON.parse(data.body); return value && typeof value === 'object' && !Array.isArray(value) ? value : null; } catch { return null; }
}

/** The verifier's feature names (verify/schemas/target.xsd) for what metadata advertises. */
export function featuresOf({resourceMetadata, metadata, openid}) {
  const features = new Set();
  const m = {...(openid || {}), ...(metadata || {})};
  const responseTypes = Array.isArray(m.response_types_supported) ? m.response_types_supported : ['code'];
  if (resourceMetadata) features.add('protected-resource-metadata');
  if (metadata) features.add('authorization-server-metadata');
  if (openid) features.add('openid-discovery');
  if (m.authorization_endpoint && responseTypes.includes('code')) features.add('authorization-code');
  if (has(m.code_challenge_methods_supported, 'S256')) features.add('pkce');
  if (has(m.code_challenge_methods_supported, 'plain')) features.add('pkce-plain');
  if (m.authorization_response_iss_parameter_supported === true) features.add('iss-parameter');
  if (m.client_id_metadata_document_supported === true) features.add('client-id-metadata-documents');
  if (m.registration_endpoint) features.add('dynamic-registration');
  if (has(m.grant_types_supported, 'refresh_token')) features.add('refresh-tokens');
  if (m.revocation_endpoint) features.add('revocation');
  if (m.introspection_endpoint) features.add('introspection');
  if (m.device_authorization_endpoint || has(m.grant_types_supported, 'urn:ietf:params:oauth:grant-type:device_code')) features.add('device-authorization-grant');
  if (has(m.grant_types_supported, 'client_credentials')) features.add('client-credentials');
  if (openid || has(m.scopes_supported, 'openid')) features.add('openid');
  if (m.userinfo_endpoint) features.add('userinfo');
  if (responseTypes.some(type => type === 'token' || type === 'id_token' || type === 'id_token token')) features.add('implicit-flow');
  if (responseTypes.some(type => type.split(' ').includes('code') && type.includes(' '))) features.add('hybrid-flow');
  if (m.claims_parameter_supported === true) features.add('claims-parameter');
  if (m.request_parameter_supported === true) features.add('request-objects');
  if (Array.isArray(m.request_object_encryption_alg_values_supported) && m.request_object_encryption_alg_values_supported.length) features.add('request-object-encryption');
  if (Array.isArray(m.id_token_encryption_alg_values_supported) && m.id_token_encryption_alg_values_supported.length) features.add('id-token-encryption');
  if (Array.isArray(m.userinfo_signing_alg_values_supported) && m.userinfo_signing_alg_values_supported.length) features.add('userinfo-signing');
  if (Array.isArray(m.userinfo_encryption_alg_values_supported) && m.userinfo_encryption_alg_values_supported.length) features.add('userinfo-encryption');
  if (has(m.subject_types_supported, 'pairwise')) features.add('pairwise-subjects');
  if (has(m.token_endpoint_auth_methods_supported, 'private_key_jwt')) features.add('private-key-jwt');
  if (has(m.token_endpoint_auth_methods_supported, 'client_secret_jwt')) features.add('client-secret-jwt');
  if (has(m.id_token_signing_alg_values_supported, 'ES256')) features.add('es256-signing');
  if (typeof m.signed_metadata === 'string') features.add('signed-metadata');
  return [...features];
}

const xmlEscape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');
const slug = text => text.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 40) || 'target';

export function descriptorText({name, issuer, resource, roles, features, scopes, hosts, description, at}) {
  return `<?xml version="1.0" encoding="utf-8"?>
<!-- Written by oauth-verify init from what ${xmlEscape(issuer)} advertised at
     ${xmlEscape(at)}. It declares only that. Before a run, add what the
     metadata cannot say: test credentials (<v:credentials>), and bindings for
     signing in (verify/README.md, "Bindings"). Run it only against a test
     tenant: the verifier makes deliberately bad requests. -->
<v:target xmlns:v="urn:corpo:verify" name="${xmlEscape(name)}" version="1">
  <v:description>${xmlEscape(description)}</v:description>
${roles.map(role => `  <v:role>${role}</v:role>`).join('\n')}
  <v:issuer>${xmlEscape(issuer)}</v:issuer>
${resource ? `  <v:resource>${xmlEscape(resource)}</v:resource>\n` : ''}  <v:profile>as advertised by its metadata</v:profile>
  <v:features>
${features.map(feature => `    <v:feature name="${feature}"/>`).join('\n')}
  </v:features>
${Object.entries(scopes).map(([purpose, value]) => `  <v:scope purpose="${purpose}">${xmlEscape(value)}</v:scope>\n`).join('')}  <v:conduct kind="production" budget="200" interval-ms="1000" ssrf-probes="false">
${hosts.map(host => `    <v:host name="${xmlEscape(host)}"/>`).join('\n')}
  </v:conduct>
  <v:bindings/>
</v:target>
`;
}

/** Writes the descriptor for the URL to out (when given) and returns {text, name, features, ...}.
    options: {ca: [PEM], connect: {"host:port": "host:port"}, intervalMs}. */
export async function init(address, {out = null, ca = [], connect = {}, intervalMs = 1000} = {}) {
  const url = new URL(address);
  if (url.protocol !== 'https:') throw Error('The issuer must be an https URL: ' + address);
  const network = new PoliteNetwork({budgets: {[url.hostname]: 6}, ca, connect, intervalMs, log: null});
  let resourceMetadata = null, resource = null, issuer;
  if (url.pathname !== '/' || url.search) resourceMetadata = await getJSON(network, 'init-resource', wellKnown(url.href, 'oauth-protected-resource'));
  const servers = Array.isArray(resourceMetadata?.authorization_servers) ? resourceMetadata.authorization_servers.filter(server => typeof server === 'string' && server.startsWith('https://')) : [];
  if (resourceMetadata && servers.length) {
    resource = typeof resourceMetadata.resource === 'string' ? resourceMetadata.resource : url.href;
    issuer = servers[0];
  } else {
    resourceMetadata = null;
    issuer = (url.origin + url.pathname).replace(/\/$/, '');
  }
  const issuerHost = new URL(issuer).hostname;
  network.budgets[issuerHost] ??= 6;
  const metadata = await getJSON(network, 'init-as', wellKnown(issuer, 'oauth-authorization-server'));
  const openid = await getJSON(network, 'init-openid', issuer.replace(/\/$/, '') + '/.well-known/openid-configuration');
  if (network.stopped) throw Error('discovery stopped: ' + network.stopped);
  if (!metadata && !openid) throw Error(`${issuer} publishes neither ${wellKnown(issuer, 'oauth-authorization-server')} nor ${issuer}/.well-known/openid-configuration`);
  for (const document of [metadata, openid].filter(Boolean)) {
    if (document.issuer !== undefined && document.issuer !== issuer) throw Error(`the metadata's issuer ${JSON.stringify(document.issuer)} is not ${issuer} (RFC 8414 3.3): nothing to verify against`);
  }
  const features = featuresOf({resourceMetadata, metadata, openid});
  const roles = ['authorization-server', ...(features.includes('openid') ? ['openid-provider'] : []), ...(resource ? ['resource-server'] : [])];
  const supported = [...(openid?.scopes_supported || []), ...(metadata?.scopes_supported || [])];
  const scopes = {};
  if (supported.includes('openid')) scopes.openid = 'openid';
  if (supported.includes('offline_access')) scopes.refresh = 'offline_access';
  // The hosts a run may reach: the issuer's, the resource's and each endpoint's.
  const hosts = new Set([issuerHost, ...(resource ? [new URL(resource).hostname] : [])]);
  for (const document of [metadata, openid].filter(Boolean)) {
    for (const key of ['authorization_endpoint', 'token_endpoint', 'jwks_uri', 'revocation_endpoint', 'introspection_endpoint', 'device_authorization_endpoint', 'userinfo_endpoint', 'registration_endpoint']) {
      try { const endpoint = new URL(document[key]); if (endpoint.protocol === 'https:') hosts.add(endpoint.hostname); } catch { /* absent */ }
    }
  }
  const name = slug(new URL(resource || issuer).hostname);
  const text = descriptorText({name, issuer, resource, roles, features, scopes, hosts: [...hosts],
    description: `${resource ? resource + ' with its authorization server ' : ''}${issuer}, as its metadata advertises`, at: new Date().toISOString()});
  if (out) writeFileSync(out, text);
  return {name, issuer, resource, roles, features, text, file: out};
}
