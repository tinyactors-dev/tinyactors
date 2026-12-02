// The verifier as a tool (docs/PLAN.md, decision 11): oauth-verify run as a
// person runs it, a child process in an empty directory, with a PATH that holds
// only node: no openssl (its test certificates are made in process) and no sxml
// binary (it reads XML with @tinyactors/sxml, in process). Against this
// project's server behind TLS (startServer): init writes a
// production descriptor from the discovery metadata, a run of it goes through
// the polite network and the path check, and the exit codes and the JUnit file
// say what happened: 0 for the deployment, 1 for a mutant that breaks a claim,
// 2 for a run that cannot complete. --replay judges the first run again.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync, mkdirSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {startServer} from './server.mjs';
import {createCA, checkCertificate} from './verify/certificates.mjs';
import {startFrontend, mutants} from './verify/testing/verify-server-deployments.mjs';
import {junit} from './verify/junit.mjs';

const root = fileURLToPath(new URL('.', import.meta.url));
const cli = join(root, 'verify/cli.mjs');
const started = Date.now();
const log = message => console.log(`[${((Date.now() - started) / 1000).toFixed(1)}s] ${message}`);
let passed = 0;
const check = (name, condition, detail = '') => { assert.ok(condition, name + (detail ? ': ' + detail : '')); passed++; };

// A directory of its own, and a PATH of node alone.
const directory = mkdtempSync(join(tmpdir(), 'oauth-verify-tool-'));
const bin = join(directory, 'bin');
mkdirSync(bin);
symlinkSync(process.execPath, join(bin, 'node'));
const env = {PATH: bin, HOME: directory};
const run = args => new Promise(resolve => execFile(process.execPath, [cli, ...args], {cwd: directory, env, maxBuffer: 64 << 20, timeout: 600000},
  (error, stdout, stderr) => resolve({code: error ? (typeof error.code === 'number' ? error.code : -1) : 0, stdout, stderr})));
const which = name => new Promise(resolve => execFile(process.execPath, ['-e', `const {delimiter,join}=require('path');const fs=require('fs');process.stdout.write(String((process.env.PATH||'').split(delimiter).some(d=>fs.existsSync(join(d,${JSON.stringify(name)})))))`], {env}, (error, stdout) => resolve(stdout === 'true')));

// The in-process test CA, as the listeners and these deployments use it.
const ca = createCA();
const certificate = ca.issue(['localhost', '127.0.0.1']);
check('Test certificates are made in process: a CA, a leaf it signed for the names, and a self-signed one it did not',
  checkCertificate(certificate.cert, ca.cert) && !checkCertificate(ca.issue(['localhost'], {selfSigned: true}).cert, ca.cert));
check('The tool runs with a PATH that holds neither openssl nor sxml', !(await which('openssl')) && !(await which('sxml')));
writeFileSync(join(directory, 'ca.pem'), ca.cert);

const address = 'localhost:9443', issuer = 'https://' + address;
const app = await startServer({port: 0, origin: issuer, authorizationProfile: 'oauth21'});
const backend = 'http://127.0.0.1:' + app.server.address().port;
const frontend = await startFrontend({backend, certificate});
const cleartext = mutants().find(mutant => mutant.name === 'cleartext-endpoint');
const broken = await startFrontend({backend, certificate, mutate: cleartext.mutate});
const options = port => ['--ca', 'ca.pem', '--connect', `${address}=127.0.0.1:${port}`];
try {
  // init: a descriptor from what the issuer advertises.
  log('init');
  const init = await run(['init', issuer, '--out', 'target.xml', '--json', ...options(frontend.port)]);
  const descriptor = existsSync(join(directory, 'target.xml')) ? readFileSync(join(directory, 'target.xml'), 'utf8') : '';
  const summary = init.code === 0 ? JSON.parse(init.stdout) : {};
  check('init writes a production descriptor from the discovery metadata, declaring what it advertises', init.code === 0
    && descriptor.includes('<v:conduct kind="production"') && descriptor.includes(`<v:issuer>${issuer}</v:issuer>`)
    && ['authorization-server-metadata', 'authorization-code', 'pkce', 'revocation', 'introspection'].every(feature => summary.features.includes(feature))
    && !summary.features.includes('openid'), init.stderr + init.stdout);
  const refused = await run(['init', 'http://localhost:9443', ...options(frontend.port)]);
  check('init refuses an issuer that is not https, with exit code 2', refused.code === 2 && /https/.test(refused.stderr), refused.stderr);

  // A run of the descriptor: production conduct, so the path check first and
  // the polite network; server-transport becomes server-path on a test CA.
  log('run against the deployment');
  const charts = ['--charts', 'server-transport,server-discovery'];
  const good = await run(['target.xml', '--report', 'report', '--junit', 'junit.xml', ...charts, ...options(frontend.port)]);
  const xml = existsSync(join(directory, 'junit.xml')) ? readFileSync(join(directory, 'junit.xml'), 'utf8') : '';
  const name = summary.name;
  const evidence = join(directory, `report/evidence/verify-${name}.xml`);
  const network = join(directory, `report/build/verify/${name}.network.jsonl`);
  check('A run with no failed claim exits 0 and writes its JUnit file with no failure', good.code === 0
    && /<testsuite name="[^"]+" tests="\d+" failures="0" errors="0"/.test(xml) && (xml.match(/<testcase /g) || []).length >= 10, good.stdout + good.stderr);
  check('The run writes its evidence and report into --report, stamped with the tool\'s version', existsSync(evidence)
    && readFileSync(evidence, 'utf8').includes('verifier="oauth-verify/') && existsSync(join(directory, `report/build/verify/${name}.html`)));
  const exchanges = existsSync(network) ? readFileSync(network, 'utf8').trim().split('\n').map(line => JSON.parse(line)) : [];
  const times = exchanges.map(entry => Date.parse(entry.at));
  check('A descriptor not declared a test goes through the polite network: logged, a request a second at most',
    times.length >= 3 && exchanges.some(entry => entry.url.endsWith('/.well-known/oauth-authorization-server')) && times.every((at, index) => index === 0 || at - times[index - 1] >= 900), JSON.stringify(times));
  const evidenceText = readFileSync(evidence, 'utf8');
  check('The path to the issuer is checked first: a certificate of no public root judges transport not observable (server-path)',
    evidenceText.includes('<t:path host="localhost" observed="true" intercepted="true"') && evidenceText.includes('chart="server-path"') && !evidenceText.includes('chart="server-transport"'));

  log('replay');
  const replay = await run(['target.xml', '--report', 'replayed', '--replay', `report/build/verify/${name}.recording.json`, '--json', ...charts]);
  const replayed = replay.code === 0 ? JSON.parse(replay.stdout) : {};
  const first = JSON.parse(readFileSync(evidence, 'utf8').match(/passed="(\d+)"/) ? JSON.stringify(Number(evidenceText.match(/ passed="(\d+)"/)[1])) : '0');
  check('--replay judges the recording again, sending nothing, with the same verdicts', replay.code === 0
    && Object.values(replayed.verdicts).filter(status => status === 'passed').length === first && replayed.network.exchanges === 0, replay.stderr);

  log('run against a mutant');
  const bad = await run(['target.xml', '--report', 'mutant', '--junit', 'mutant.xml', ...charts, ...options(broken.port)]);
  const badXML = existsSync(join(directory, 'mutant.xml')) ? readFileSync(join(directory, 'mutant.xml'), 'utf8') : '';
  check('A run in which a claim fails exits 1, and its JUnit file has the failure', bad.code === 1
    && /failures="[1-9]\d*"/.test(badXML) && badXML.includes('<failure ') && /failed \S+: server-discovery#/.test(bad.stdout), bad.stdout + bad.stderr);

  const missing = descriptor.replace('<v:bindings/>', '<v:bindings><v:binding name="sign-in" module="./no-such-binding.mjs"/></v:bindings>');
  writeFileSync(join(directory, 'missing.xml'), missing);
  const incomplete = await run(['missing.xml', '--report', 'incomplete', ...charts, ...options(frontend.port)]);
  const invalid = await run([join(root, 'verify/schemas/target.xsd')]);
  check('A run that cannot complete (a binding that does not load, a document that is not a descriptor) exits 2',
    incomplete.code === 2 && /could not complete/.test(incomplete.stderr) && invalid.code === 2, incomplete.stderr + invalid.stderr);
  const violation = junit({target: {name: 't', roles: ['authorization-server']}, verdicts: {}, entries: [], unchecked: [], violations: [{processor: 'urn:verify:http', event: 'http.request', direction: 'request', problems: ['$: missing url']}]});
  check('A contract violation is a JUnit error (and the CLI\'s exit code 2)', /errors="1"/.test(violation) && violation.includes('type="contract-violation"'));
} finally {
  await frontend.close();
  await broken.close();
  await app.close();
  if (process.env.VERIFY_TOOL_KEEP) console.log('kept', directory); else rmSync(directory, {recursive: true, force: true});
}
console.log(`oauth-verify as a tool: ${passed} checks passed`);
