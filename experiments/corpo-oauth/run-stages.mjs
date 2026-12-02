// Runs every stage of test-stages.json, each in a process of its own, side by
// side, and records each stage's outcome in evidence/stages.json. Unlike
// test-runner.mjs it does not stop at the first failure: the dashboard shows
// every stage's latest result, stamped with the source fingerprint it ran at.
//
//   node run-stages.mjs                 every stage but the external ones
//   node run-stages.mjs <name|file>...  only these stages (merged into the record)
import {spawn} from 'node:child_process';
import {readFileSync, writeFileSync, mkdirSync, renameSync, existsSync} from 'node:fs';
import {availableParallelism} from 'node:os';
import {createHash} from 'node:crypto';
import {sourceFingerprint} from './testing/source-fingerprint.mjs';

const fileHash = file => createHash('sha256').update(readFileSync(file)).digest('hex');

const external = new Set(['Official OIDF']);
// The lab stages run whole worlds of charts and take minutes on a loaded machine.
const timeoutMs = Number(process.env.STAGE_TIMEOUT_MS) || 600_000;
const stages = JSON.parse(readFileSync('test-stages.json', 'utf8'));
const wanted = process.argv.slice(2);
const selected = stages.filter(([name, file]) =>
  wanted.length ? wanted.includes(name) || wanted.includes(file) : !external.has(name));
if (!selected.length) throw Error('No stage matches ' + wanted.join(', '));

const fingerprint = sourceFingerprint();
const recordPath = 'evidence/stages.json';
const record = existsSync(recordPath) ? JSON.parse(readFileSync(recordPath, 'utf8')) : {stages: {}};

const tools = process.cwd() + '/.tools';
const environment = {
  ...process.env,
  TINYACTORS_BIN: process.env.TINYACTORS_BIN ?? tools + '/tinyactors',
  SXML_BIN: process.env.SXML_BIN ?? tools + '/sxml',
  CORPO_DASHBOARD_PUBLISH: '0',
  CORPO_FAST_FEEDBACK: '0',
  ...(!process.env.CHROMIUM_BIN && existsSync('/opt/pw-browsers/chromium') ? {CHROMIUM_BIN: '/opt/pw-browsers/chromium'} : {}),
};
// Stages that exercise a runtime the tests no longer run by default: they run
// only when CORPO_RUNTIMES selects it, and are recorded as skipped otherwise.
const runtimes = (process.env.CORPO_RUNTIMES ?? 'embedded').split(',').map(s => s.trim());
const needs = {'Canonical I/O replay': 'cli'};

function run([name, file, extra = {}]) {
  if (needs[name] && !runtimes.includes(needs[name]))
    return Promise.resolve({name, file, status: 'skipped', reason: 'needs CORPO_RUNTIMES=' + needs[name],
      elapsedMs: 0, fingerprint, finished: new Date().toISOString(), output: ''});
  const command = file.endsWith('.py') ? 'python3' : process.execPath;
  const started = performance.now();
  return new Promise(resolve => {
    const child = spawn(command, [file], {env: {...environment, ...extra}, stdio: ['ignore', 'pipe', 'pipe']});
    let output = '';
    child.stdout.on('data', data => output += data);
    child.stderr.on('data', data => output += data);
    const timer = setTimeout(() => { output += `\n[timed out after ${timeoutMs} ms]`; child.kill('SIGKILL'); }, timeoutMs);
    child.on('close', code => {
      clearTimeout(timer);
      resolve({name, file, status: code === 0 ? 'passed' : 'failed', exitCode: code,
        elapsedMs: Math.round(performance.now() - started), fingerprint, fileHash: fileHash(file),
        finished: new Date().toISOString(), output: output.slice(-4000)});
    });
  });
}

// A stage that builds a lab world (lab/world.mjs, directly or through the client
// verifier's kit) holds several gigabytes at its peak; two of them side by side
// overrun a container's memory and the kernel kills both. They take one heavy
// slot, one at a time, while the other stages run beside them.
const heavy = ([, file]) => file.endsWith('.mjs') && /lab\/world\.mjs|client-test-kit\.mjs/.test(readFileSync(file, 'utf8'));
let heavySlot = Promise.resolve();
function runStage(stage) {
  if (!heavy(stage)) return run(stage);
  const turn = heavySlot.then(() => run(stage));
  heavySlot = turn.catch(() => {});
  return turn;
}

const queue = [...selected];
const results = [];
await Promise.all(Array.from({length: Math.min(availableParallelism(), queue.length)}, async () => {
  while (queue.length) {
    const result = await runStage(queue.shift());
    results.push(result);
    console.log(`${{passed: 'pass', skipped: 'skip'}[result.status] ?? 'FAIL'} ${result.name} (${result.elapsedMs} ms)`);
  }
}));

if (sourceFingerprint() !== fingerprint) console.error('Sources changed during the run: these results are stale already.');
for (const result of results) record.stages[result.name] = result;
record.updated = new Date().toISOString();
mkdirSync('evidence', {recursive: true});
writeFileSync(recordPath + '.tmp', JSON.stringify(record, null, 2) + '\n');
renameSync(recordPath + '.tmp', recordPath);
const failed = results.filter(r => r.status === 'failed');
console.log(`${results.filter(r => r.status === 'passed').length}/${results.length} stages passed, ${failed.length} failed`);
process.exitCode = failed.length ? 1 : 0;
