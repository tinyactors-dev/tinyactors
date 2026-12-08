#!/usr/bin/env node
// mise run wasm-host:t262: test262 on Node.js's WebAssembly engine. Each test is prepared as
// test262/run-one.sh prepares it (strict mode, the harness files, a Script's $262 from
// test262/host-262.js, the skips of test262/skips.xml), compiled with --target wasm-host (with
// --runtime when merged) and run against tinyscript-runtime.wasm, and classified as run-one.sh
// classifies it. Each result line has run-one.sh's columns:
//   path <TAB> outcome <TAB> reason <TAB> features <TAB> detail
//
//   node tests/wasm-host/t262.mjs --tinyscript BIN --runtime WASM --test262 DIR --skips TSV
//       --tests FILE --out FILE [--jobs N] [--timeout S] [--merged]
//
// A pool of workers runs the tests, each with the runtime compiled once; a worker that runs past a
// test's timeout is stopped and replaced.
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, symlinkSync, writeFileSync } from 'node:fs';
import { availableParallelism, tmpdir } from 'node:os';
import { basename, dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { isMainThread, parentPort, Worker, workerData } from 'node:worker_threads';
import { Runtime } from './host.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const harnessDirectory = join(here, '../../test262');

// The tests a worker runs before it is replaced, so that the instances it made are released.
const TESTS_PER_WORKER = 200;

if (isMainThread) await main();
else await work(workerData);

async function main() {
    const options = { jobs: Math.max(1, availableParallelism() >> 1), timeout: 10 };
    for (let i = 2; i < process.argv.length; i++) {
        const argument = process.argv[i];
        if (argument === '--merged') options.merged = true;
        else if (argument.startsWith('--')) options[argument.slice(2)] = process.argv[++i];
    }
    for (const required of ['tinyscript', 'runtime', 'test262', 'skips', 'tests', 'out'])
        if (!options[required]) {
            console.error('usage: t262.mjs --tinyscript BIN --runtime WASM --test262 DIR --skips TSV --tests FILE --out FILE [--jobs N] [--timeout S] [--merged]');
            process.exit(2);
        }
    for (const path of ['tinyscript', 'runtime', 'test262']) options[path] = resolve(options[path]);
    options.jobs = Number(options.jobs);
    options.timeout = Number(options.timeout);
    const tests = readFileSync(options.tests, 'utf8').split('\n').filter(Boolean);
    const scratch = mkdtempSync(join(tmpdir(), 'wasm-host-t262-'));
    const results = [];
    let next = 0, done = 0;
    const started = Date.now();

    await new Promise((resolve) => {
        const spawn = (index) => {
            if (next >= tests.length) {
                if (done === tests.length) resolve();
                return;
            }
            const worker = new Worker(fileURLToPath(import.meta.url), { workerData: { ...options, scratch: join(scratch, String(index)) } });
            let current = null, timer = null, ran = 0, ended = false;
            const end = () => {
                if (ended) return;
                ended = true;
                clearTimeout(timer);
                worker.terminate();
                spawn(index);
            };
            const give = () => {
                if (next >= tests.length || ran >= TESTS_PER_WORKER) return end();
                current = tests[next++];
                ran++;
                worker.postMessage(current);
                timer = setTimeout(() => {
                    results.push([current, 'fail', 'timeout', '', `no result in ${options.timeout} s`]);
                    current = null;
                    report();
                    end();
                }, options.timeout * 1000);
            };
            const report = () => {
                if (++done % 500 === 0) console.error(`wasm-host t262: ${done}/${tests.length} (${((Date.now() - started) / 1000).toFixed(0)} s)`);
                if (done === tests.length) resolve();
            };
            worker.on('message', (row) => {
                if (row === 'ready') return give();
                clearTimeout(timer);
                results.push(row);
                current = null;
                report();
                give();
            });
            worker.on('error', (error) => {
                if (current) {
                    results.push([current, 'fail', 'runtime-error', '', `worker: ${String(error.message).split('\n')[0]}`]);
                    current = null;
                    report();
                }
                end();
            });
            worker.on('exit', () => {
                if (current) {
                    results.push([current, 'fail', 'runtime-error', '', 'the worker exited']);
                    current = null;
                    report();
                }
                end();
            });
        };
        for (let index = 0; index < Math.min(options.jobs, tests.length); index++) spawn(index);
    });

    rmSync(scratch, { recursive: true, force: true });
    const text = results.map((row) => row.map((field) => String(field).replaceAll('\t', ' ').replaceAll('\n', ' ')).join('\t'))
        .sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
    writeFileSync(options.out, text.length ? `${text.join('\n')}\n` : '');
    console.error(`wasm-host t262: ${tests.length} tests in ${((Date.now() - started) / 1000).toFixed(1)} s with ${options.jobs} workers`);
}

async function work(options) {
    const runtimeModule = options.merged ? null : await WebAssembly.compile(readFileSync(options.runtime));
    const skips = readFileSync(options.skips, 'utf8').split('\n').filter(Boolean).map((line) => line.split('\t'));
    mkdirSync(options.scratch, { recursive: true });
    const work = mkdtempSync(join(options.scratch, 'worker.'));
    writeFileSync(join(work, 'print.js'), 'function print(message) { console.log(message); }\n');
    parentPort.on('message', async (test) => parentPort.postMessage(await runTest(test)));
    parentPort.postMessage('ready');

    // The keys run-one.sh reads, from test262/frontmatter.awk's assignments.
    function frontmatter(source) {
        const printed = spawnSync('awk', ['-f', join(harnessDirectory, 'frontmatter.awk'), source], { encoding: 'utf8' }).stdout;
        const fields = {};
        for (const line of printed.split('\n')) {
            const equals = line.indexOf('=');
            if (equals > 0) fields[line.slice(0, equals)] = line.slice(equals + 2, -1);
        }
        const words = (key) => (fields[key] ? fields[key].split(' ') : []);
        return { flags: words('flags'), includes: words('includes'), features: words('features'),
                 negativePhase: fields.negative_phase ?? '' };
    }

    // The first entry of the skip table that selects the test, as run-one.sh finds it.
    function skipOf(test, meta) {
        for (const [kind, name, cause, text] of skips) {
            if (kind === 'path') {
                if (test === name || test.startsWith(`${name}/`)) return [cause, text];
                continue;
            }
            const names = kind === 'flag' ? meta.flags : kind === 'feature' ? meta.features : kind === 'include' ? meta.includes : null;
            if (names && names.includes(name)) return [cause, text];
        }
        return null;
    }

    // Why a compile failed, from the CLI's message, as run-one.sh reads it.
    function compileFailure(stderr, status) {
        if (status === null) return 'timeout';
        if (/^tinyscript: ([^ ]*:[0-9]+:[0-9]+: syntax error: |could not read source)/m.test(stderr)) return 'compile-error';
        if (/^tinyscript: [^ ]*:[0-9]+:[0-9]+: could not read imported source /m.test(stderr)) return 'unreadable-import';
        if (/^tinyscript: ([^ ]*:[0-9]+:[0-9]+: |could not compile)/m.test(stderr)) return 'unsupported';
        return 'runtime-error';
    }

    async function runTest(test) {
        const source = join(options.test262, 'test', test);
        const meta = frontmatter(source);
        const features = meta.features.join(',');
        const skip = skipOf(test, meta);
        if (skip) return [test, 'skip', skip[0], features, skip[1]];
        const module = meta.flags.includes('module'), async = meta.flags.includes('async');

        const caseDirectory = join(work, 'case');
        rmSync(caseDirectory, { recursive: true, force: true });
        mkdirSync(caseDirectory);
        const name = basename(test);
        // As run-one.sh: every fixture beside the test, and the directory as import() candidates.
        let candidates = [];
        for (const fixture of readdirSync(dirname(source)))
            if (fixture.includes('_FIXTURE') && statSync(join(dirname(source), fixture)).isFile()) {
                symlinkSync(join(dirname(source), fixture), join(caseDirectory, fixture));
                candidates = ['--import-candidates', '.'];
            }
        const text = readFileSync(source, 'utf8');
        const parts = module ? [] : ['"use strict";\n'];
        const harness = join(options.test262, 'harness');
        // A module test that names $262 imports host-262.js's, with the host's %AbstractModuleSource%.
        const sourced = module && text.includes('$262');
        if (sourced) {
            writeFileSync(join(caseDirectory, 'host-262.js'), readFileSync(join(harnessDirectory, 'host-262.js')));
            writeFileSync(join(work, 'host.js'), 'import { host262 as $host262 } from "./host-262.js";\n' +
                'import { AbstractModuleSource as $abstractModuleSource } from "tinyscript:module-source";\n' +
                '$host262().AbstractModuleSource = $abstractModuleSource;\n');
        }
        const files = [join(work, 'print.js'), ...(sourced ? [join(work, 'host.js')] : []), join(harness, 'assert.js'), join(harness, 'sta.js'),
                       ...(async ? [join(harness, 'doneprintHandle.js')] : []), ...meta.includes.map((include) => join(harness, include)), source];
        for (const file of files) parts.push(readFileSync(file, 'utf8'), '\n');
        writeFileSync(join(caseDirectory, name), parts.join(''));

        const image = join(caseDirectory, `${name}.wasm`);
        // A Script test that names AbstractModuleSource gets the host's on $262 (host-source.js).
        let host = 'host-262.js#host262';
        if (!module && text.includes('AbstractModuleSource')) {
            writeFileSync(join(caseDirectory, 'host-source.js'), 'import { host262 } from "./host-262.js";\n' +
                'import { AbstractModuleSource } from "tinyscript:module-source";\n' +
                'export function sourced() { const made = host262(); made.AbstractModuleSource = AbstractModuleSource; return made; }\n');
            host = 'host-source.js#sourced';
        }
        const global = module ? [] : ['--script', '--global', `$host262=${host}`];
        if (!module) writeFileSync(join(caseDirectory, 'host-262.js'), readFileSync(join(harnessDirectory, 'host-262.js')));
        const link = options.merged ? ['--runtime', options.runtime] : ['--no-link'];
        const compiled = spawnSync(options.tinyscript, ['build', '--target', 'wasm-host', ...candidates, ...global, ...link, '--out', image, name],
                                   { cwd: caseDirectory, encoding: 'utf8', timeout: options.timeout * 1000 });
        let kind = '', detail = '', output = '';
        if (compiled.status !== 0) {
            const stderr = compiled.stderr || String(compiled.error ?? '');
            kind = compileFailure(stderr, compiled.status);
            detail = stderr.split('\n')[0].replace(/^tinyscript: /, '');
        } else {
            const lines = [];
            try {
                const bytes = readFileSync(image);
                const runtime = options.merged ? await Runtime.load(bytes) : new Runtime(runtimeModule);
                runtime.onOutput = (text) => lines.push(text);
                if (test.startsWith('intl402/')) { /* run-one.sh's --locale-data and --time-zone-data. */
                    runtime.localeData = join(harnessDirectory, 'intl-data');
                    runtime.timeZoneData = join(harnessDirectory, 'intl-zones');
                }
                if (options.merged) await runtime.openMerged();
                else await runtime.open(bytes);
                if (!module) runtime.run('host262');
                if (runtime.program.main) runtime.run('main');
            } catch (error) {
                const message = String(error?.message ?? error);
                kind = message.includes('instruction budget exhausted') ? 'timeout' : 'runtime-error';
                detail = message.split('\n')[0];
            }
            output = lines.join('');
        }

        let outcome = 'pass', reason = '';
        if (meta.negativePhase) {
            const expected = ['parse', 'early', 'resolution'].includes(meta.negativePhase) ? 'compile-error' : 'runtime-error';
            if (kind !== expected) {
                outcome = 'fail';
                if (kind) reason = kind;
                else { reason = 'wrong-output'; detail = `expected a ${meta.negativePhase} error`; }
            }
        } else if (kind) {
            outcome = 'fail';
            reason = kind;
        } else if (async && !/^Test262:AsyncTestComplete/m.test(output)) {
            outcome = 'fail';
            reason = 'wrong-output';
            detail = output.split('\n').find((line) => line.startsWith('Test262:AsyncTestFailure')) ?? 'no Test262:AsyncTestComplete';
        }
        return [test, outcome, reason, features, detail];
    }
}
