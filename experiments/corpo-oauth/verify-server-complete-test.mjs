// The server verifier against the complete profile (work/VERIFIER-BRIEF.md),
// a stage of its own beside verify-server-test.mjs:
//  1. server.mjs in its complete profile (every optional feature) behind a TLS
//     frontend passes every feature chart, the not-claimed paths unused;
//  2. a feature mutant per optional feature, each a small change at the
//     frontend breaking the feature's key requirement, fails exactly the claims
//     it breaks, run with the charts of its feature only.
// Scenario cases: scenarios/verify-server-complete.xml. Evidence:
// evidence/verify-server-complete.xml and evidence/verify-corpo-complete.xml.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {generateKeyPairSync, sign} from 'node:crypto';
import {existsSync, readFileSync, writeFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {startServer} from './server.mjs';
import {sxmlPath} from './toolchain.mjs';
import {verify, readTarget} from './verify/run.mjs';
import {provisioningBinding} from './verify/bindings/server-corpo.mjs';
import {makeCA, startFrontend, featureMutants} from './verify/testing/verify-server-deployments.mjs';

const root = fileURLToPath(new URL('.', import.meta.url));
const source = 'scenarios/verify-server-complete.xml';
execFileSync(sxmlPath(), ['validate', '--schema', 'schemas/features.xsd', source]);
const cases = JSON.parse(execFileSync(sxmlPath(), ['xquery', '--context-item=' + source, '--method=json', 'queries/features-json.xq'], {encoding: 'utf8'}));
const fingerprint = execFileSync('python3', ['fingerprint.py'], {encoding: 'utf8'}).trim();
// The verifier stamps its evidence with this project's source fingerprint only when given it.
process.env.OAUTH_VERIFY_FINGERPRINT = fingerprint;
const checks = [];
const check = (name, condition, detail = '') => { assert.ok(condition, name + (detail ? ': ' + detail : '')); checks.push(name); };
const counts = report => Object.values(report.verdicts).reduce((all, status) => ({...all, [status]: (all[status] || 0) + 1}), {});
const failed = report => Object.entries(report.verdicts).filter(([, status]) => status === 'failed').map(([claim]) => claim).sort();
const failures = report => report.entries.filter(entry => entry.status === 'failed').map(entry => `${entry.claim} at ${entry.chart}#${entry.state}: ${entry.observation}`).join('\n');
const started = Date.now();
const log = message => console.log(`[${((Date.now() - started) / 1000).toFixed(1)}s] ${message}`);



// A software publisher the deployment trusts (softwareStatementIssuers): the
// provisioning binding asks it to sign the verifier's software statements.
const publisherKey = generateKeyPairSync('rsa', {modulusLength: 2048});
const publisher = {iss: 'https://publisher.verifier.example', singleInstance: false,
  jwks: {keys: [{...publisherKey.publicKey.export({format: 'jwk'}), kid: 'publisher-1', use: 'sig', alg: 'RS256'}]}};
const part = value => Buffer.from(JSON.stringify(value)).toString('base64url');
const softwareStatement = async claims => {
  const input = part({alg: 'RS256', kid: 'publisher-1', typ: 'JWT'}) + '.' + part({iss: publisher.iss, iat: Math.floor(Date.now() / 1000), ...claims});
  return input + '.' + sign('sha256', Buffer.from(input), publisherKey.privateKey).toString('base64url');
};

const ca = makeCA();
const certificate = ca.issue(['localhost']);
const frontends = [];
let app;
try {
  log('starting the complete deployment');
  // A freshness-capable authentication processor (the fixture's attested
  // time), and a registration limit the mutants' many registrations stay under.
  app = await startServer({port: 0, origin: 'https://localhost:8445', authorizationProfile: 'complete', fixtureAuthTimeAvailable: true,
    softwareStatementIssuers: [publisher], registrationRequestsPerMinute: 100000, registrationConcurrentLimit: 64});
  const backend = 'http://127.0.0.1:' + app.server.address().port;
  const run = async (frontend, options = {}) => verify('verify/targets/corpo-complete.xml', {
    ca: [ca.ca], connect: {'localhost:8445': '127.0.0.1:' + frontend.port}, ...options,
    bindings: {provisioning: provisioningBinding({permit: clientId => app.authorizeIntrospection(clientId), softwareStatement})},
  });
  const front = async (mutate = {}) => { const frontend = await startFrontend({backend, certificate, mutate}); frontends.push(frontend); return frontend; };

  // --- 1. The complete deployment passes ------------------------------------
  const report = await run(await front());
  log('complete ' + JSON.stringify(counts(report)) + ': failed ' + failed(report).join(' '));
  check('The verifier passes every claim it judges on the corpo complete deployment, with no contract violation',
    failed(report).length === 0 && report.violations.length === 0, failures(report) + JSON.stringify(report.violations));
  const target = readTarget('verify/targets/corpo-complete.xml');
  const featureCharts = ['server-client-credentials', 'server-implicit', 'server-hybrid', 'server-claims', 'server-encryption', 'server-pairwise',
    'server-request-object', 'server-client-configuration', 'server-software-statement', 'server-signed-metadata', 'server-webfinger',
    'server-jwt-authentication', 'server-dpop', 'server-revocation-jsonp', 'server-web-message', 'server-introspection-members', 'server-cimd'];
  const passedIn = chart => report.entries.some(entry => entry.chart === chart && entry.status === 'passed');
  check('Every optional feature chart judges the complete deployment, none of them by its not-claimed path',
    featureCharts.every(passedIn) && !report.entries.some(entry => featureCharts.includes(entry.chart) && entry.status === 'not-claimed')
    && target.features.length >= 20,
    featureCharts.filter(chart => !passedIn(chart)).join(' ') + ' ' + report.entries.filter(entry => featureCharts.includes(entry.chart) && entry.status === 'not-claimed').map(entry => entry.chart + '#' + entry.state).join(' '));
  check('The complete run judges at least 800 claims and lists the claims of its roles it did not check',
    (counts(report).passed || 0) >= 800 && report.unchecked.length > 0 && report.unchecked.every(claim => !(claim in report.verdicts)));
  const evidence = readFileSync(root + 'evidence/verify-corpo-complete.xml', 'utf8');
  check('The complete run writes its evidence and summary with no token or secret in them',
    evidence.includes('<t:unchecked claim=') && !/eyJ[A-Za-z0-9_-]{20,}\./.test(evidence) && !/client_secret"?\s*[:=]\s*"?[A-Za-z0-9_-]{16,}/.test(evidence)
    && existsSync(root + 'build/verify/corpo-complete.html'));

  // --- 2. Feature mutants fail ---------------------------------------------
  const baseline = new Set(Object.entries(report.verdicts).filter(([, status]) => status === 'passed').map(([claim]) => claim));
  const list = featureMutants();
  const outcomes = [];
  for (let index = 0; index < list.length; index += 5) {
    outcomes.push(...await Promise.all(list.slice(index, index + 5).map(async mutant => ({mutant,
      report: await run(await front(mutant.mutate), {charts: mutant.charts, out: root + 'build/verify-server/feature-mutants/' + mutant.name})}))));
  }
  for (const {mutant, report: mutated} of outcomes) {
    const broken = failed(mutated);
    const missing = mutant.expected.filter(claim => !broken.includes(claim));
    const extra = broken.filter(claim => !mutant.expected.includes(claim));
    log(`feature mutant ${mutant.name}: failed ${broken.length} (${broken.join(' ')})`);
    check(`Feature mutant ${mutant.name} (${mutant.description}) fails the claims it breaks and no other`,
      mutant.expected.length > 0 && missing.length === 0 && extra.length === 0 && mutated.violations.length === 0 && mutant.expected.every(claim => baseline.has(claim)),
      `missing ${missing.join(' ')}; unexpected ${extra.join(' ')}; violations ${JSON.stringify(mutated.violations)}\n${failures(mutated)}`);
  }
} finally {
  for (const frontend of frontends) await frontend.close();
  if (app) await app.close();
  ca.close();
}

for (const scenario of cases) for (const name of scenario.checks) assert.ok(checks.includes(name), 'Undischarged XML check ' + name);
for (const name of checks) assert.ok(cases.some(scenario => scenario.checks.includes(name)), 'Undeclared assertion ' + name);
const escape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('"', '&quot;');
writeFileSync('evidence/verify-server-complete.xml', '<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="' + fingerprint + '">'
  + cases.map(scenario => `<t:result scenario="${scenario.id}" engine="tinyactors-embedded" profile="complete" status="passed" assertions="${scenario.checks.length}">${scenario.checks.map(name => '<t:check>' + escape(name) + '</t:check>').join('')}</t:result>`).join('')
  + '</t:results>\n');
log(`${checks.length} complete-profile server verifier checks passed`);
