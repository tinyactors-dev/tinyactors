// The server verifier (verify/), proven three ways (work/VERIFIER-BRIEF.md):
//  1. this project's deployment passes: server.mjs in its oauth21 and
//     oidc-dynamic profiles behind a TLS frontend with a test CA, verified as a
//     black box through its bindings;
//  2. broken deployments fail: mutants, each a small change at the frontend,
//     fail exactly the claims they break;
//  3. an independent implementation: oidc-provider (npm) through the same
//     verifier.
// Scenario cases: scenarios/verify-server.xml. Evidence: evidence/verify-server.xml,
// and each run's own evidence/verify-<target>.xml.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {existsSync, readFileSync, writeFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {startServer} from './server.mjs';
import {sxmlPath} from './toolchain.mjs';
import {verify, readTarget, chartClaims} from './verify/run.mjs';
import {USER_AGENT} from './verify/pilot/network.mjs';
import {loadContracts, validate, messageSchema} from './verify/contract.mjs';
import {listenerProbe, Network} from './verify/probes.mjs';
import {provisioningBinding} from './verify/bindings/server-corpo.mjs';
import {makeCA, startFrontend, mutants, installOIDCProvider, startOIDCProvider} from './verify/testing/verify-server-deployments.mjs';

const root = fileURLToPath(new URL('.', import.meta.url));
const source = 'scenarios/verify-server.xml';
execFileSync(sxmlPath(), ['validate', '--schema', 'schemas/features.xsd', source]);
const cases = JSON.parse(execFileSync(sxmlPath(), ['xquery', '--context-item=' + source, '--method=json', 'queries/features-json.xq'], {encoding: 'utf8'}));
const fingerprint = execFileSync('python3', ['fingerprint.py'], {encoding: 'utf8'}).trim();
// The verifier stamps its evidence with this project's source fingerprint only when given it.
process.env.OAUTH_VERIFY_FINGERPRINT = fingerprint;
const checks = [], skipped = new Map();
const check = (name, condition, detail = '') => { assert.ok(condition, name + (detail ? ': ' + detail : '')); checks.push(name); };
const counts = report => Object.values(report.verdicts).reduce((all, status) => ({...all, [status]: (all[status] || 0) + 1}), {});
const failed = report => Object.entries(report.verdicts).filter(([, status]) => status === 'failed').map(([claim]) => claim).sort();
const failures = report => report.entries.filter(entry => entry.status === 'failed').map(entry => `${entry.claim} at ${entry.chart}#${entry.state}: ${entry.observation}`).join('\n');
const started = Date.now();
const log = message => console.log(`[${((Date.now() - started) / 1000).toFixed(1)}s] ${message}`);

// --- The contracts and descriptors ------------------------------------------
const contracts = loadContracts();
check('Every verifier processor message has an XSD type the runner validates against with sxml',
  contracts.messages.length >= 30 && contracts.processors.length === 9 && contracts.messages.every(message => message.schema.id === message.id && contracts.processors.some(processor => processor.uri === message.processor)));
const targets = ['corpo-strict', 'corpo-dynamic', 'oidc-provider'].map(name => readTarget(`verify/targets/${name}.xml`));
check('Every target descriptor validates against target.xsd', targets.every(target => target.roles.length && target.issuer.startsWith('https://')));
const pkce = messageSchema(contracts, 'urn:verify:crypto', 'crypto.pkce.ok', ['reply']);
const navigated = messageSchema(contracts, 'urn:verify:sign-in', 'sign-in.navigated', ['reply']);
check('A message outside its contract is refused by the validator',
  validate(pkce.schema, {type: 'urn:verify:crypto', event: 'crypto.pkce.ok', data: {verifier: 'v', challenge: 'c', method: 'plain'}}).length > 0
  && validate(navigated.schema, {type: 'urn:verify:sign-in', event: 'sign-in.navigated', data: {url: 'https://a.example/', method: 'GET', pages: [], extra: 1}}).length > 0
  && validate(pkce.schema, {type: 'urn:verify:crypto', event: 'crypto.pkce.ok', data: {verifier: 'v', challenge: 'c', method: 'S256'}}).length === 0);

const ca = makeCA();
const certificate = ca.issue(['localhost']);
const apps = [], frontends = [];
try {
  // The listener probe, which the client verifier serves its endpoints with:
  // a request to it is delivered within its contract and answered.
  {
    const listener = listenerProbe({...ca.issue(['localhost']), publicHost: 'localhost'});
    const delivered = [];
    const context = {deliver(event, data) {
      const schema = messageSchema(contracts, 'urn:verify:listener', event, ['event']);
      delivered.push(validate(schema.schema, {type: 'urn:verify:listener', event, data}));
      listener.perform('listener.respond', {id: data.id, status: 200, headers: {'content-type': 'text/plain'}, body: 'heard ' + data.method}, context);
    }};
    const [, opened] = await listener.perform('listener.open', {path: '/callback'}, context);
    const port = new URL(opened.url).port;
    const network = new Network({ca: [ca.ca], connect: {['localhost:' + port]: '127.0.0.1:' + port}});
    const [kind, response] = await network.request({url: opened.url + '?code=x', method: 'GET'});
    await listener.perform('listener.close', {listener: opened.listener}, context);
    listener.close();
    check('The listener probe serves an HTTPS request and delivers it to its chart within its contract',
      kind === 'http.response' && response.status === 200 && response.body === 'heard GET' && delivered.length === 1 && delivered[0].length === 0 && response.tls.authorized);
  }

  // --- The deployments: server.mjs behind a TLS frontend ---------------------
  log('starting the deployments');
  const deploy = async ({profile, origin, ...options}) => {
    const app = await startServer({port: 0, origin, authorizationProfile: profile, ...options});
    apps.push(app);
    return {app, backend: 'http://127.0.0.1:' + app.server.address().port};
  };
  const [strict, dynamic, stale] = await Promise.all([
    // The mutants share this backend, four at a time: a registration limit
    // their registrations stay under.
    deploy({profile: 'oauth21', origin: 'https://localhost:8443', registrationRequestsPerMinute: 100000, registrationConcurrentLimit: 64}),
    // A freshness-capable authentication processor, as a Dynamic OpenID
    // provider's production deployment requires (docs/PRODUCTION.md): the
    // fixture's attested authentication time stands in for it.
    deploy({profile: 'oidc-dynamic', origin: 'https://localhost:8444', fixtureAuthTimeAvailable: true}),
    deploy({profile: 'oidc-dynamic', origin: 'https://localhost:8444'}),
  ]);
  const front = async (deployment, options = {}) => {
    const frontend = await startFrontend({backend: deployment.backend, certificate, ...options});
    frontends.push(frontend);
    return frontend;
  };
  const run = async (descriptor, deployment, frontend, address, out) => verify(descriptor, {
    ca: [ca.ca], connect: {[address]: '127.0.0.1:' + frontend.port}, out,
    bindings: {provisioning: provisioningBinding({permit: clientId => deployment.app.authorizeIntrospection(clientId)})},
  });
  log('deployments ready');

  // --- 1. This project's deployment passes ----------------------------------
  const [strictReport, dynamicReport, staleReport] = await Promise.all([
    run('verify/targets/corpo-strict.xml', strict, await front(strict), 'localhost:8443'),
    run('verify/targets/corpo-dynamic.xml', dynamic, await front(dynamic), 'localhost:8444'),
    run('verify/targets/corpo-dynamic.xml', stale, await front(stale), 'localhost:8444', root + 'build/verify-server/freshness'),
  ]);
  log('strict ' + JSON.stringify(counts(strictReport)) + ', dynamic ' + JSON.stringify(counts(dynamicReport)));
  const transport = cases.find(c => c.id === 'verify-server-transport-deployment').claims.map(href => href.split('#')[1]);
  check('The corpo deployment behind its TLS frontend passes every transport check: TLS 1.2 accepted, TLS 1.0, 1.1 and null ciphers refused, the certificate validated, no cleartext answer',
    transport.every(claim => dynamicReport.verdicts[claim] === 'passed' && [undefined, 'passed', 'not-claimed'].includes(strictReport.verdicts[claim])),
    transport.filter(claim => dynamicReport.verdicts[claim] !== 'passed' || strictReport.verdicts[claim] === 'failed').join(' '));
  check('The verifier passes every claim it judges on the corpo oauth21 deployment, with no contract violation',
    failed(strictReport).length === 0 && strictReport.violations.length === 0, failures(strictReport) + JSON.stringify(strictReport.violations));
  check('The strict run judges at least 140 claims and lists the claims of its roles it did not check',
    (counts(strictReport).passed || 0) >= 140 && strictReport.unchecked.length > 0 && strictReport.unchecked.every(claim => !(claim in strictReport.verdicts)));
  const evidence = readFileSync(root + 'evidence/verify-corpo-strict.xml', 'utf8');
  check('The run writes its evidence and readable summary',
    evidence.includes('<t:result claim="rfc8414-b0136" status="passed"') && evidence.includes('<t:unchecked claim=') && !/eyJ[A-Za-z0-9_-]{20,}\./.test(evidence)
    && existsSync(root + 'build/verify/corpo-strict.html'));
  check('The verifier passes every claim it judges on the corpo oidc-dynamic deployment, with no contract violation',
    failed(dynamicReport).length === 0 && dynamicReport.violations.length === 0, failures(dynamicReport) + JSON.stringify(dynamicReport.violations));
  check('ID token, UserInfo and max_age checks pass on the corpo oidc-dynamic deployment',
    ['oidc-core-b0069', 'oidc-core-b0071', 'oidc-core-b0075', 'oidc-core-b0081', 'oidc-core-b0415', 'oidc-core-b0746'].every(claim => dynamicReport.verdicts[claim] === 'passed'));
  check('A dynamic deployment without a freshness-capable authentication processor fails max_age (auth_time) and nothing else',
    JSON.stringify(failed(staleReport)) === JSON.stringify(['oidc-core-b0074', 'oidc-core-b0745', 'oidc-core-b0746']), failures(staleReport));

  // --- 2. Broken deployments fail -------------------------------------------
  const baseline = new Set(Object.entries(strictReport.verdicts).filter(([, status]) => status === 'passed').map(([claim]) => claim));
  const list = mutants();
  const outcomes = [];
  for (let index = 0; index < list.length; index += 4) {
    outcomes.push(...await Promise.all(list.slice(index, index + 4).map(async mutant => {
      const frontend = await front(strict, {
        certificate: mutant.certificate === 'self-signed' ? ca.issue(['localhost'], {selfSigned: true}) : certificate,
        tls: mutant.tls || {}, mutate: mutant.mutate || {},
      });
      const report = await run('verify/targets/corpo-strict.xml', strict, frontend, 'localhost:8443', root + 'build/verify-server/mutants/' + mutant.name);
      return {mutant, report};
    })));
  }
  for (const {mutant, report} of outcomes) {
    const broken = failed(report);
    const missing = mutant.expected.filter(claim => !broken.includes(claim));
    const extra = broken.filter(claim => !mutant.expected.includes(claim));
    log(`mutant ${mutant.name}: failed ${broken.length} (${broken.join(' ')})`);
    check(`Mutant ${mutant.name} (${mutant.description}) fails the claims it breaks` + (mutant.strict === false ? '' : ' and no other'),
      missing.length === 0 && (mutant.strict === false || extra.length === 0) && report.violations.length === 0
      && mutant.expected.every(claim => baseline.has(claim)),
      `missing ${missing.join(' ')}; unexpected ${extra.join(' ')}; violations ${JSON.stringify(report.violations)}\n${failures(report)}`);
  }

  // --- Conduct toward a production target -----------------------------------
  // The strict deployment, described as someone else's service (no spacing and
  // a large budget, so the test stays short): every request goes through the
  // polite network with its User-Agent, the path to the issuer is checked (the
  // test CA is no public root, so the path counts as intercepted and transport
  // is not judged), the private-address CIMD probe is not sent, the recording
  // replays to the same verdicts, and a 429 stops the run.
  {
    const agents = new Set(), paths = [];
    const watched = await front(strict, {mutate: {request(exchange) { agents.add(exchange.headers['user-agent']); paths.push(exchange.path); }}});
    const production = {kind: 'production', ssrfProbes: false, intervalMs: 0, budget: 5000};
    const charts = ['server-transport', 'server-discovery', 'server-registration', 'server-cimd'];
    const out = root + 'build/verify-server/production';
    const polite = await verify('verify/targets/corpo-strict.xml', {ca: [ca.ca], connect: {'localhost:8443': '127.0.0.1:' + watched.port}, out, charts, conduct: production,
      bindings: {provisioning: provisioningBinding({permit: clientId => strict.app.authorizeIntrospection(clientId)})}});
    const transportClaims = chartClaims(root + 'verify/charts/server-transport.scxml').states.flatMap(state => state.claims);
    check('A production target is reached only through the polite network: a generic User-Agent on every request, its requests counted against its budget',
      polite.network && polite.network.used.localhost > 0 && agents.size === 1 && agents.has(USER_AGENT),
      JSON.stringify(polite.network) + ' ' + JSON.stringify([...agents]));
    check('The path to a production target is checked before transport is judged: a certificate that chains to no public root makes every transport claim not observable, saying why',
      polite.plan.includes('server-path') && !polite.plan.includes('server-transport') && polite.paths[0].observed && polite.paths[0].intercepted === true
      && transportClaims.every(claim => polite.entries.some(entry => entry.claim === claim && entry.chart === 'server-path' && entry.status === 'not-observable' && /intercepted/.test(entry.observation)))
      && !polite.entries.some(entry => entry.chart === 'server-transport') && polite.violations.length === 0,
      JSON.stringify(polite.paths) + JSON.stringify(polite.violations));
    check('The private-address CIMD probe is sent only to a test deployment',
      polite.entries.some(entry => entry.state === 'privateNotSent' && entry.status === 'not-observable') && !polite.entries.some(entry => entry.state === 'privateRefused'));
    const sent = paths.length;
    const replayed = await verify('verify/targets/corpo-strict.xml', {out: out + '-replay', charts, conduct: production, replay: out + '/build/verify/corpo-strict.recording.json',
      bindings: {provisioning: provisioningBinding({permit: () => {}})}});
    check('A production run is recorded, and its recording replays to the same verdicts without sending anything',
      JSON.stringify(replayed.verdicts) === JSON.stringify(polite.verdicts) && paths.length === sent,
      Object.keys(polite.verdicts).filter(claim => replayed.verdicts[claim] !== polite.verdicts[claim]).map(claim => claim + ' ' + polite.verdicts[claim] + '/' + replayed.verdicts[claim]).join(' '));
    const limited = await front(strict, {mutate: {request(exchange) { if (exchange.path.startsWith('/register')) return {...exchange, reply: {status: 429, headers: {'retry-after': '60', 'content-type': 'application/json'}, body: Buffer.from('{"error":"too_many_requests"}')}}; }}});
    const stopped = await verify('verify/targets/corpo-strict.xml', {ca: [ca.ca], connect: {'localhost:8443': '127.0.0.1:' + limited.port}, out: out + '-stopped', charts, conduct: production});
    check('A production target that answers 429 stops the run: nothing more is sent, and the report says why',
      typeof stopped.network.stopped === 'string' && stopped.violations.some(violation => violation.direction === 'conduct')
      && readFileSync(out + '-stopped/evidence/verify-corpo-strict.xml', 'utf8').includes('<t:stopped>'), JSON.stringify(stopped.network));
  }

  // --- 3. An independent implementation -------------------------------------
  const entry = await installOIDCProvider(root);
  if (!entry) {
    console.log('oidc-provider could not be installed (offline?): the independent run is skipped');
    skipped.set('verify-server-independent', 'oidc-provider could not be installed from npm');
  } else {
    const provider = await startOIDCProvider({entry, issuer: 'https://localhost:9443', certificate});
    frontends.push(provider);
    const report = await verify('verify/targets/oidc-provider.xml', {ca: [ca.ca], connect: {'localhost:9443': '127.0.0.1:' + provider.port}});
    log('oidc-provider ' + JSON.stringify(counts(report)) + ': failed ' + failed(report).join(' '));
    check('oidc-provider is verified with no contract violation', report.violations.length === 0 && (counts(report).passed || 0) >= 100, JSON.stringify(report.violations));
    check('oidc-provider fails only what its defaults leave off or allow: frame protection on its development sign-in pages, POST at its authorization endpoint, no nonce in refreshed ID tokens, http redirect and jwks URIs refused at registration, and authorization errors redirected before the user signed in',
      JSON.stringify(failed(report)) === JSON.stringify(['mcp-security-b0015', 'oauth21-13-b0078', 'oauth21-13-b0455', 'oauth21-13-b0476', 'oauth21-13-b0477', 'oauth21-13-b0479', 'oauth21-17-b0080', 'oauth21-17-b0501', 'oauth21-17-b0502', 'oauth21-17-b0504', 'oauth21-17-b0517', 'oidc-core-b0106', 'oidc-core-b0162', 'oidc-core-b0715', 'oidc-registration-b0050', 'rfc9700-b0108', 'rfc9700-b0141', 'rfc9700-b0375', 'rfc9700-b0409', 'rfc9700-b0410', 'rfc9700-b0412']), failures(report));
  }
} finally {
  for (const frontend of frontends) await frontend.close();
  for (const app of apps) await app.close();
  ca.close();
}

for (const scenario of cases) {
  if (skipped.has(scenario.id)) continue;
  for (const name of scenario.checks) assert.ok(checks.includes(name), 'Undischarged XML check ' + name);
}
for (const name of checks) assert.ok(cases.some(scenario => scenario.checks.includes(name)), 'Undeclared assertion ' + name);
const escape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('"', '&quot;');
// The profiles each case ran in: the transport checks ran against both deployments.
const profilesOf = id => id === 'verify-server-transport-deployment' ? ['oauth21', 'oidc-dynamic'] : ['verify-server-dynamic', 'verify-server-freshness'].includes(id) ? ['oidc-dynamic'] : ['oauth21'];
writeFileSync('evidence/verify-server.xml', '<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="oauth21" fingerprint="' + fingerprint + '">'
  + cases.flatMap(scenario => profilesOf(scenario.id).map(profile => skipped.has(scenario.id)
    ? `<t:result scenario="${scenario.id}" engine="tinyactors-embedded" profile="${profile}" status="skipped" assertions="0"><t:reason>${escape(skipped.get(scenario.id))}</t:reason></t:result>`
    : `<t:result scenario="${scenario.id}" engine="tinyactors-embedded" profile="${profile}" status="passed" assertions="${scenario.checks.length}">${scenario.checks.map(name => '<t:check>' + escape(name) + '</t:check>').join('')}</t:result>`)).join('')
  + '</t:results>\n');
log(`${checks.length} server verifier checks passed`);
