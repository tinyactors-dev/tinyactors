// A smoke test of the live test provider: node site/provider-smoke.mjs [BASE] [HOST]
// registers a public client, runs an authorization code flow with PKCE through
// the fixture sign-in and the consent page, redeems the code, calls UserInfo and
// /mcp, and revokes the refresh token. BASE is where to connect (default
// http://127.0.0.1:8787, the forwarder); HOST the Host header to send (default
// the PUBLIC_ORIGIN's). Prints one line per step; exits 1 on the first failure.
import {createHash, randomBytes} from 'node:crypto';

const base = process.argv[2] || 'http://127.0.0.1:8787';
const host = process.argv[3] || new URL(process.env.PUBLIC_ORIGIN || 'https://ta-oauth-lab.exe.xyz:8787').host;
const origin = 'https://' + host;
const jar = new Map();
const step = (name, ok, detail = '') => { console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${detail ? ': ' + String(detail).replace(/([?&](code|state)=)[^&#\s]+/g, '$1…').slice(0, 160) : ''}`); if (!ok) process.exit(1); };

async function call(url, {method = 'GET', form, json, headers = {}} = {}) {
  const target = new URL(url.replace(origin, base));
  const cookie = [...jar].map(([k, v]) => k + '=' + v).join('; ');
  const response = await fetch(target, {method, redirect: 'manual', headers: {host, ...(cookie ? {cookie} : {}), ...(form ? {'content-type': 'application/x-www-form-urlencoded'} : {}), ...(json ? {'content-type': 'application/json'} : {}), ...headers},
    body: form ? new URLSearchParams(form).toString() : json ? JSON.stringify(json) : undefined});
  for (const line of response.headers.getSetCookie()) { const [pair] = line.split(';'); const at = pair.indexOf('='); jar.set(pair.slice(0, at), pair.slice(at + 1)); }
  return {status: response.status, location: response.headers.get('location'), text: await response.text(), headers: response.headers};
}
const hiddenInputs = html => Object.fromEntries([...html.matchAll(/<input[^>]*type="hidden"[^>]*>/g)].map(([tag]) => [/name="([^"]*)"/.exec(tag)?.[1], (/value="([^"]*)"/.exec(tag)?.[1] || '').replaceAll('&amp;', '&').replaceAll('&quot;', '"')]).filter(([k]) => k));

const metadata = JSON.parse((await call(origin + '/.well-known/openid-configuration')).text);
step('metadata', metadata.issuer === origin, metadata.issuer);
const redirect = 'https://client.example/callback';
const registered = await call(metadata.registration_endpoint, {method: 'POST', json: {client_name: 'Smoke test client', redirect_uris: [redirect], token_endpoint_auth_method: 'none', grant_types: ['authorization_code', 'refresh_token'], response_types: ['code'], scope: 'openid mcp:read offline_access'}});
const client = JSON.parse(registered.text);
step('registration', registered.status === 201 && client.client_id, registered.status + ' ' + (client.client_id || registered.text.slice(0, 200)));
const verifier = randomBytes(32).toString('base64url'), challenge = createHash('sha256').update(verifier).digest('base64url'), state = randomBytes(12).toString('base64url'), nonce = randomBytes(12).toString('base64url');
const authorize = new URL(metadata.authorization_endpoint);
for (const [k, v] of Object.entries({response_type: 'code', client_id: client.client_id, redirect_uri: redirect, scope: 'openid mcp:read offline_access', state, nonce, code_challenge: challenge, code_challenge_method: 'S256', resource: origin + '/mcp', prompt: 'consent'})) authorize.searchParams.set(k, v);
let response = await call(authorize.href);
step('authorize redirects to the fixture sign-in', response.status === 302 && response.location?.includes('/fixture/sign-in'), response.status + ' ' + (response.location || response.text.slice(0, 200)));
const signInState = new URL(response.location).searchParams.get('state');
response = await call(response.location);
step('fixture sign-in page', response.status === 200 && response.text.includes('Test deployment'));
response = await call(origin + '/fixture/sign-in', {method: 'POST', form: {state: signInState, user: 'alice'}});
step('sign in as alice', response.status === 303 && response.location?.includes('/login/authentication/callback'), response.status);
response = await call(response.location);
let guard = 0;
while ([302, 303].includes(response.status) && (response.location?.startsWith(origin) || response.location?.startsWith("/")) && guard++ < 5) response = await call(new URL(response.location, origin).href);
step('consent page', response.status === 200 && /consent/i.test(response.text), response.status + ' ' + response.text.slice(0, 200));
const fields = hiddenInputs(response.text);
response = await call(origin + '/consent', {method: 'POST', form: {...fields, approve: 'yes'}});
guard = 0;
while ([302, 303].includes(response.status) && (response.location?.startsWith(origin) || response.location?.startsWith("/")) && guard++ < 5) response = await call(new URL(response.location, origin).href);
const back = response.location ? new URL(response.location) : null;
step('consent approved, code returned to the client', back?.origin === 'https://client.example' && back.searchParams.get('code') && back.searchParams.get('state') === state && back.searchParams.get('iss') === origin, response.status + ' ' + (response.location || response.text.slice(0, 300)));
response = await call(metadata.token_endpoint, {method: 'POST', form: {grant_type: 'authorization_code', code: back.searchParams.get('code'), redirect_uri: redirect, client_id: client.client_id, code_verifier: verifier, resource: origin + '/mcp'}});
const tokens = JSON.parse(response.text);
step('token', response.status === 200 && tokens.access_token && tokens.id_token, response.status + ' ' + Object.keys(tokens).join(','));
response = await call(metadata.userinfo_endpoint, {headers: {authorization: 'Bearer ' + tokens.access_token}});
step('userinfo', response.status === 200 && JSON.parse(response.text).sub, response.status + ' ' + response.text.slice(0, 120));
response = await call(origin + '/mcp', {method: 'POST', json: {jsonrpc: '2.0', id: 1, method: 'ping'}, headers: {authorization: 'Bearer ' + tokens.access_token, accept: 'application/json, text/event-stream', 'mcp-protocol-version': '2025-11-25'}});
step('MCP ping with the token', response.status === 200, response.status + ' ' + response.text.slice(0, 120));
if (tokens.refresh_token) {
  response = await call(metadata.revocation_endpoint, {method: 'POST', form: {token: tokens.refresh_token, client_id: client.client_id}});
  step('revoke the refresh token', response.status === 200, String(response.status));
}
console.log('provider smoke test passed');
