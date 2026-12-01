// One verifier run the site's owner asked for: node site/verifier/run-target.mjs RUN_DIRECTORY
//
// RUN_DIRECTORY/request.json says what to check:
//   {mode: "discovery", url}            fetch the URL's discovery metadata first
//   {mode: "manual", issuer, authorizationEndpoint, tokenEndpoint, revocationEndpoint?}
//                                       a server that publishes no metadata (GitHub)
//   {clientId, redirectURI}             the public client the requests name
//
// It is the pilot's phase A (verify/pilot/PHASES.md) for any server: no sign-in,
// nothing but invalid input and public documents, no redirect followed, the
// polite network of verify/pilot/network.mjs (a generic User-Agent, one request
// a second per host, a stop at 429 or a page asking automated clients to stop),
// and at most 200 requests in the whole run. It writes RUN_DIRECTORY/target.xml
// (a descriptor declaring only what the target advertises),
// RUN_DIRECTORY/evidence/verify-<name>.xml and RUN_DIRECTORY/build/verify/<name>.html
// with the pilot's report writer, and prints its progress as JSON lines on stdout.
import {lookup} from 'node:dns/promises';
import {existsSync, readFileSync, writeFileSync} from 'node:fs';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import ipaddr from 'ipaddr.js';
import {compileCharts, Host} from '@tinyactors/node';
import {readTarget, chartClaims, roleClaims} from '../../verify/run.mjs';
import {loadContracts, messageSchema, validate} from '../../verify/contract.mjs';
import {httpProbe, tlsProbe, cryptoProbe, clockProbe} from '../../verify/probes.mjs';
import {PoliteNetwork, USER_AGENT} from '../../verify/pilot/network.mjs';
import {writeReport} from '../../verify/pilot/run.mjs';

const here = fileURLToPath(new URL('.', import.meta.url));
const project = resolve(here, '../..');
const verifyDirectory = join(project, 'verify');
const pilotDirectory = join(verifyDirectory, 'pilot');

export const RUN_BUDGET = 200;
const CHART_TIMEOUT_MS = 240000;
const STATUS_ORDER = ['failed', 'passed', 'needs-sign-in', 'not-observable', 'not-claimed'];
const SIGN_IN_REASONS = /no access token was issued|no token was issued|needs a token|no refresh token|no code was issued/i;
const CLAUDE_CLIENT = {id: 'https://claude.ai/oauth/mcp-oauth-client-metadata', redirect: 'https://claude.ai/api/mcp/auth_callback'};

const emit = event => process.stdout.write(JSON.stringify({at: new Date().toISOString(), ...event}) + '\n');

// The pilot's polite network, with two changes for a run the owner starts:
// one budget for the whole run (200 requests, the hosts still limited to the
// target's own), and github.com allowed when the owner names it (the pilot
// refuses it only because a cloud session's egress proxy adds a token there;
// this VM has none).
class SiteNetwork extends PoliteNetwork {
  constructor(options) {
    super(options);
    this.total = 0;
  }
  allow(host) { if (!(host in this.budgets)) this.budgets[host] = RUN_BUDGET; }
  admit(host) {
    if (this.stopped) return ['PILOT_STOPPED', 'the run stopped: ' + this.stopped];
    if (!(host in this.budgets)) return ['PILOT_HOST', 'host ' + host + ' is not one of the target\'s hosts'];
    if (this.total >= RUN_BUDGET) return ['PILOT_BUDGET', 'the run\'s budget of ' + RUN_BUDGET + ' requests is spent'];
    this.total++;
    this.used[host] = (this.used[host] || 0) + 1;
    return null;
  }
  record(entry) {
    super.record(entry);
    emit({type: 'exchange', number: this.exchanges.length, total: this.total, ...entry});
  }
}

// A host the owner names must be a public one: the VM would otherwise be a
// way into loopback or link-local addresses.
// VERIFY_ALLOW_PRIVATE_HOSTS=1 lifts this for a local test against a deployment
// on loopback; the site's service never sets it.
async function publicHost(host) {
  if (process.env.VERIFY_ALLOW_PRIVATE_HOSTS === '1') return;
  const addresses = await lookup(host, {all: true});
  for (const {address} of addresses) {
    const range = ipaddr.process(address).range();
    if (range !== 'unicast') throw Error(`${host} resolves to ${address} (${range}), not a public address`);
  }
}

function wellKnown(base, name) {
  const url = new URL(base);
  return url.origin + '/.well-known/' + name + url.pathname.replace(/\/$/, '');
}

async function getJSON(network, label, url) {
  const [kind, data] = await network.request({label, url, method: 'GET', headers: {accept: 'application/json'}});
  if (kind !== 'http.response' || data.status !== 200) return null;
  try { const value = JSON.parse(data.body); return value && typeof value === 'object' && !Array.isArray(value) ? value : null; } catch { return null; }
}

const has = (list, value) => Array.isArray(list) && list.includes(value);

// What the metadata advertises, in the verifier's feature vocabulary.
function featuresOf({resourceMetadata, metadata, openid, published}) {
  const features = new Set();
  const m = {...(openid || {}), ...(metadata || {})};
  if (resourceMetadata) features.add('protected-resource-metadata');
  if (metadata && published) features.add('authorization-server-metadata');
  if (openid) features.add('openid-discovery');
  if (m.authorization_endpoint && (!m.response_types_supported || has(m.response_types_supported, 'code'))) features.add('authorization-code');
  if (Array.isArray(m.code_challenge_methods_supported) && m.code_challenge_methods_supported.length) features.add('pkce');
  if (m.authorization_response_iss_parameter_supported === true) features.add('iss-parameter');
  if (m.client_id_metadata_document_supported === true) features.add('client-id-metadata-documents');
  if (m.registration_endpoint) features.add('dynamic-registration');
  if (has(m.grant_types_supported, 'refresh_token')) features.add('refresh-tokens');
  if (m.revocation_endpoint) features.add('revocation');
  if (m.introspection_endpoint) features.add('introspection');
  if (m.device_authorization_endpoint || has(m.grant_types_supported, 'urn:ietf:params:oauth:grant-type:device_code')) features.add('device-authorization-grant');
  if (has(m.grant_types_supported, 'urn:ietf:params:oauth:grant-type:token-exchange')) features.add('token-exchange');
  if (has(m.grant_types_supported, 'client_credentials')) features.add('client-credentials');
  if (openid || has(m.scopes_supported, 'openid')) features.add('openid');
  if (m.userinfo_endpoint) features.add('userinfo');
  return [...features];
}

const xmlEscape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');

function descriptor({name, description, roles, issuer, resource, features, scopes, client, hosts, profile}) {
  return `<?xml version="1.0" encoding="utf-8"?>
<!-- Written by site/verifier/run-target.mjs from what the target advertised at
     ${xmlEscape(new Date().toISOString())}. It declares only that: the features
     come from its metadata (or, for a server without metadata, from the
     endpoints the owner entered). Phase A: no sign-in, no bindings. -->
<v:target xmlns:v="urn:corpo:verify" name="${xmlEscape(name)}" version="1">
  <v:description>${xmlEscape(description)}</v:description>
${roles.map(role => `  <v:role>${role}</v:role>`).join('\n')}
  <v:issuer>${xmlEscape(issuer)}</v:issuer>
${resource ? `  <v:resource>${xmlEscape(resource)}</v:resource>\n` : ''}  <v:profile>${xmlEscape(profile)}</v:profile>
  <v:features>
${features.map(feature => `    <v:feature name="${feature}"/>`).join('\n')}
  </v:features>
${Object.entries(scopes).map(([purpose, value]) => `  <v:scope purpose="${purpose}">${xmlEscape(value)}</v:scope>`).join('\n')}
  <v:credentials>
    <v:client purpose="cimd-public" id="${xmlEscape(client.id)}" auth-method="none" redirect-uri="${xmlEscape(client.redirect)}"/>
  </v:credentials>
  <v:conduct kind="production" budget="${RUN_BUDGET}" interval-ms="1000" ssrf-probes="false">
${hosts.map(host => `    <v:host name="${xmlEscape(host)}"/>`).join('\n')}
  </v:conduct>
  <v:bindings/>
</v:target>
`;
}

function chartFile(name) {
  const pilot = join(pilotDirectory, 'charts', name + '.scxml');
  return existsSync(pilot) ? pilot : join(verifyDirectory, 'charts', name + '.scxml');
}
// As the pilot's runner: pilot-common.js is served with server-common.js in front of it.
function scriptText(source) {
  if (source === 'pilot-common.js') return readFileSync(join(verifyDirectory, 'charts/server-common.js'), 'utf8') + '\n' + readFileSync(join(pilotDirectory, 'charts', source), 'utf8');
  const pilot = join(pilotDirectory, 'charts', source);
  return readFileSync(existsSync(pilot) ? pilot : join(verifyDirectory, 'charts', source), 'utf8');
}

// The I/O processors, each message checked against verify/contracts/processors.xml.
function processors({contracts, implementations, violations}) {
  const result = {};
  for (const {name, uri} of contracts.processors) {
    const implementation = implementations[name];
    result[uri] = {
      async receive(send) {
        const event = send.event;
        const data = send.data === undefined ? {} : JSON.parse(JSON.stringify(send.data));
        const request = messageSchema(contracts, uri, event, ['request']);
        const problems = request ? validate(request.schema, {type: uri, event, data}) : [`no request ${event} in the contract of ${uri}`];
        if (problems.length || !implementation) {
          violations.push({processor: uri, event, direction: 'request', problems: problems.length ? problems : ['no implementation of ' + name + ' in a phase A run']});
          try { send.fail(); } catch { /* closed */ }
          return;
        }
        let reply;
        try { reply = await implementation.perform(event, data, {deliver() {}}); } catch (error) {
          violations.push({processor: uri, event, direction: 'perform', problems: [String(error.stack || error)]});
          try { send.fail(); } catch { /* closed */ }
          return;
        }
        const [replyEvent, replyData] = reply;
        const schema = messageSchema(contracts, uri, replyEvent, ['reply']);
        const errors = schema ? validate(schema.schema, {type: uri, event: replyEvent, data: replyData}) : [`no reply ${replyEvent} in the contract of ${uri}`];
        if (errors.length) {
          violations.push({processor: uri, event: replyEvent, direction: 'reply', problems: errors});
          try { send.fail(); } catch { /* closed */ }
          return;
        }
        try { send.answer(replyEvent, replyData); } catch { /* closed */ }
      },
    };
  }
  return result;
}

function withTimeout(promise, ms, what) {
  let timer;
  return Promise.race([promise, new Promise((_, reject) => { timer = setTimeout(() => reject(Error(what + ' timed out')), ms); })]).finally(() => clearTimeout(timer));
}

function slug(text) { return text.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 40) || 'target'; }

export async function run(directory) {
  const request = JSON.parse(readFileSync(join(directory, 'request.json'), 'utf8'));
  const client = {id: request.clientId || CLAUDE_CLIENT.id, redirect: request.redirectURI || CLAUDE_CLIENT.redirect};
  const network = new SiteNetwork({budgets: {}, log: join(directory, 'network.jsonl'), timeoutMs: 20000});
  const started = new Date();
  let issuer, resource = null, metadata = null, openid = null, resourceMetadata = null, manual = false;

  if (request.mode === 'manual') {
    manual = true;
    issuer = new URL(request.issuer).href.replace(/\/$/, '');
    metadata = {issuer, authorization_endpoint: request.authorizationEndpoint, token_endpoint: request.tokenEndpoint,
      ...(request.revocationEndpoint ? {revocation_endpoint: request.revocationEndpoint} : {}), response_types_supported: ['code']};
    for (const address of [issuer, request.authorizationEndpoint, request.tokenEndpoint, request.revocationEndpoint].filter(Boolean)) {
      const url = new URL(address);
      if (url.protocol !== 'https:') throw Error(address + ' is not an https address');
      await publicHost(url.hostname);
      network.allow(url.hostname);
    }
    emit({type: 'step', text: `No discovery: the endpoints entered describe ${issuer}`});
  } else {
    const url = new URL(request.url);
    if (url.protocol !== 'https:') throw Error('The address must be https');
    await publicHost(url.hostname);
    network.allow(url.hostname);
    emit({type: 'step', text: 'Discovery: fetching the metadata ' + url.href + ' advertises'});
    // A resource first (RFC 9728): its metadata names the authorization server.
    if (url.pathname !== '/' || url.search) {
      resourceMetadata = await getJSON(network, 'discover-resource', wellKnown(url.href, 'oauth-protected-resource'));
    }
    if (!resourceMetadata) {
      const root = await getJSON(network, 'discover-resource-root', url.origin + '/.well-known/oauth-protected-resource');
      if (root && root.resource && new URL(root.resource).origin === url.origin && Array.isArray(root.authorization_servers)) resourceMetadata = root;
    }
    if (resourceMetadata) {
      resource = typeof resourceMetadata.resource === 'string' ? resourceMetadata.resource : url.href;
      const servers = Array.isArray(resourceMetadata.authorization_servers) ? resourceMetadata.authorization_servers : [];
      issuer = servers.find(server => typeof server === 'string' && server.startsWith('https://'));
      emit({type: 'step', text: `Protected resource ${resource}; authorization server ${issuer || '(none named)'}`});
      if (!issuer) issuer = url.origin;
    } else {
      issuer = (url.origin + url.pathname).replace(/\/$/, '');
    }
    const issuerHost = new URL(issuer).hostname;
    if (!(issuerHost in network.budgets)) { await publicHost(issuerHost); network.allow(issuerHost); }
    metadata = await getJSON(network, 'discover-as', wellKnown(issuer, 'oauth-authorization-server'));
    openid = await getJSON(network, 'discover-openid', issuer + '/.well-known/openid-configuration');
    if (!metadata && !openid) throw Error(`${issuer} publishes neither ${wellKnown(issuer, 'oauth-authorization-server')} nor ${issuer}/.well-known/openid-configuration. For a server without metadata (GitHub), describe its endpoints instead.`);
    emit({type: 'step', text: `Authorization server metadata: ${metadata ? 'found' : 'none'}; OpenID configuration: ${openid ? 'found' : 'none'}`});
    for (const doc of [metadata, openid].filter(Boolean)) for (const key of ['authorization_endpoint', 'token_endpoint', 'jwks_uri', 'revocation_endpoint', 'introspection_endpoint', 'device_authorization_endpoint', 'userinfo_endpoint', 'registration_endpoint']) {
      try { const host = new URL(doc[key]).hostname; if (!(host in network.budgets) && new URL(doc[key]).protocol === 'https:') { await publicHost(host); network.allow(host); } } catch { /* absent */ }
    }
  }

  const features = featuresOf({resourceMetadata, metadata, openid, published: !manual});
  const roles = ['authorization-server', ...(features.includes('openid') ? ['openid-provider'] : []), ...(resource ? ['resource-server'] : [])];
  const scopes = {};
  const supported = [...((openid || {}).scopes_supported || []), ...((metadata || {}).scopes_supported || [])];
  if (supported.includes('openid')) scopes.openid = 'openid';
  if (supported.includes('offline_access')) scopes.refresh = 'offline_access';
  const name = 'site-' + slug(new URL(resource || issuer).hostname);
  const hosts = Object.keys(network.budgets);
  writeFileSync(join(directory, 'target.xml'), descriptor({
    name, roles, issuer, resource, features, scopes, client, hosts,
    description: manual ? `${issuer}, described by its endpoints (it publishes no metadata), observed without signing in` : `${resource ? resource + ' with its authorization server ' : ''}${issuer}, as its metadata advertises, observed without signing in`,
    profile: manual ? 'as entered: endpoints without published metadata' : 'as advertised by its metadata',
  }));
  const target = readTarget(join(directory, 'target.xml'));
  emit({type: 'descriptor', name, roles, features, hosts});

  // The plan: phase A's charts, as the pilot runs them for Amp.
  const paths = [];
  for (const host of [new URL(issuer).hostname, ...(resource ? [new URL(resource).hostname] : [])].filter((host, index, all) => all.indexOf(host) === index)) paths.push(await network.path(host));
  const intercepted = paths.some(path => path.intercepted || !path.observed);
  const plan = [intercepted ? 'pilot-path' : 'server-transport', ...(manual ? [] : ['server-discovery']), ...(resource ? ['pilot-resource', 'pilot-mcp-discovery'] : []), 'pilot-authorization', 'pilot-endpoints'];
  emit({type: 'plan', plan, paths: paths.map(path => ({host: path.host, publicRoot: path.publicRoot, intercepted: path.intercepted}))});

  const files = [...new Set(plan.map(chartFile))];
  const linked = Object.fromEntries(files.map(file => { const chart = chartClaims(file); return [chart.name, chart]; }));
  const contracts = loadContracts();
  const violations = [];
  const implementations = {http: httpProbe(network), tls: tlsProbe(network), crypto: cryptoProbe(), clock: clockProbe()};
  const compiled = compileCharts(files.map(file => ({name: file.slice(file.lastIndexOf('/') + 1), text: readFileSync(file, 'utf8')})), {resolver: (base, source) => scriptText(source)});
  const host = new Host(compiled, {system: 'verify-site', datamodel: 'native', ioProcessors: processors({contracts, implementations, violations}), log: () => {}});
  compiled.close();
  const entries = [], observations = [];
  let context = {paths, ...(manual ? {metadata} : {})};
  try {
    for (const chart of plan) {
      if (chart === 'pilot-path') context.hsts = network.hsts || {};
      if (network.stopped) { violations.push({chart, direction: 'chart', problems: ['not run: ' + network.stopped]}); emit({type: 'chart', chart, status: 'skipped', reason: network.stopped}); continue; }
      emit({type: 'chart', chart, status: 'started'});
      const actor = host.spawn(chart, {params: {target, context}});
      let done;
      try { done = await withTimeout(actor.done, CHART_TIMEOUT_MS, 'chart ' + chart); } catch (error) {
        violations.push({chart, direction: 'chart', problems: [String(error.message || error)]});
        try { actor.terminate(); } catch { /* ended */ }
        emit({type: 'chart', chart, status: 'timed-out'});
        continue;
      }
      if (done?.aborted) violations.push({chart, direction: 'chart', problems: ['aborted: ' + done.aborted]});
      const tally = {};
      for (const verdict of done?.verdicts || []) {
        let status = verdict.status;
        if (status === 'not-observable' && SIGN_IN_REASONS.test(verdict.observation || '')) status = 'needs-sign-in';
        tally[status] = (tally[status] || 0) + verdict.claims.length;
        for (const claim of verdict.claims) entries.push({claim, chart, state: verdict.state, status, debatable: !!verdict.debatable, observation: verdict.observation || ''});
        const state = linked[chart]?.states.find(candidate => candidate.id === verdict.state);
        const unlinked = verdict.claims.filter(claim => !state?.claims.includes(claim));
        if (unlinked.length) violations.push({chart, direction: 'verdict', problems: [`state ${verdict.state} judges ${unlinked.join(' ')} without linking it`]});
      }
      for (const observation of done?.observations || []) observations.push({chart, ...observation});
      // Keep the endpoints entered when discovery is skipped.
      context = {...context, ...(done?.context || {}), ...(manual ? {metadata: {...metadata, ...(done?.context?.metadata || {})}} : {})};
      emit({type: 'chart', chart, status: 'done', tally, aborted: done?.aborted || ''});
    }
  } finally {
    host.close();
    network.save(join(directory, 'recording.json'));
  }
  const claims = {};
  for (const entry of entries) (claims[entry.claim] ??= []).push(entry);
  const verdicts = Object.fromEntries(Object.entries(claims).map(([claim, list]) => [claim, STATUS_ORDER.find(status => list.some(entry => entry.status === status))]));
  const debatable = Object.fromEntries(Object.entries(claims).map(([claim, list]) => [claim, list.some(entry => entry.debatable && entry.status === verdicts[claim])]));
  const unchecked = roleClaims(target.roles).filter(claim => !(claim in verdicts));
  const report = {target, plan, paths, intercepted, verdicts, debatable, entries, observations, violations, unchecked, replayed: false,
    network: network.summary(), userAgent: USER_AGENT, started: started.toISOString(), finished: new Date().toISOString(), context: {}};
  writeReport(report, directory);
  const counts = {};
  for (const status of Object.values(verdicts)) counts[status] = (counts[status] || 0) + 1;
  emit({type: 'finished', name, counts, unchecked: unchecked.length, violations: violations.length, requests: network.total, stopped: network.stopped || ''});
  return report;
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  try { await run(resolve(process.argv[2])); process.exit(0); } catch (error) {
    emit({type: 'error', text: String(error.message || error)});
    process.exit(1);
  }
}
