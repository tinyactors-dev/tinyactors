#!/usr/bin/env node
// mise run wasm-host:test: each program compiled with --target wasm runs on Node.js's WebAssembly
// engine against tinyscript-runtime.wasm, and must print what tinyscript run prints for it (its
// console output, then main's result as JSON). A program listed in expected-failures.txt must fail,
// with the reason given there; one that passes fails the run until its line goes.
//
//   node tests/wasm-host/test.mjs --tinyscript build/tinyscript --runtime build/tinyscript-runtime.wasm [--all] [--wasmtime] [file...]
//
// --wasmtime runs each program on Wasmtime instead (tests/wasm-host/wasmtime-run.py, through uv);
// --merged compiles each program with --link into one module with the runtime and runs that.
// --stress N collects at every Nth intrinsic call the runtime would collect at, to test the module's
// shadow stack of roots (slow: each collection walks the whole heap).
//
// The default programs are tests/wasm-host/ladder/ and tests/wasm-host/dynamic/ (code compiled at run
// time; with --core, which names the core runtime, each must end with its UNSUPPORTED refusal),
// plus the host service checks. --all adds every tests/*.js and tests/*.ts, whose failures
// are reported but do not fail the run.
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { basename, dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Runtime, customSections, resultText } from './host.mjs';
import { checkBuiltins } from './builtins-check.mjs';
import { checkTimers } from './timers-check.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const options = { files: [], all: false };
for (let i = 2; i < process.argv.length; i++) {
    const argument = process.argv[i];
    if (argument === '--tinyscript') options.tinyscript = process.argv[++i];
    else if (argument === '--runtime') options.runtime = process.argv[++i];
    else if (argument === '--all') options.all = true;
    else if (argument === '--wasmtime') options.wasmtime = true;
    else if (argument === '--merged') options.merged = true;
    else if (argument === '--core') options.core = true;
    else if (argument === '--stress') options.stress = Number(process.argv[++i]);
    else options.files.push(argument);
}
if (!options.tinyscript || !options.runtime) {
    console.error('usage: test.mjs --tinyscript BIN --runtime WASM [--all] [file...]');
    process.exit(2);
}

const ladder = readdirSync(join(here, 'ladder')).sort().map((name) => join(here, 'ladder', name));
// Programs that compile code their host gives them at run time, each answered from the replies/
// beside it (tinyscript run --host-replies).
const dynamic = readdirSync(join(here, 'dynamic')).filter((name) => /\.(js|ts)$/.test(name)).sort().map((name) => join(here, 'dynamic', name));
// The bytecode depth fixture runs here too, with a different exhaustion contract.
const services = ['wasm-timer-settlement.js', 'wasm-mixed-deadlines.js', 'abort.js', 'timers.js', 'order-catalog.ts',
    'atomics.js', 'atomics-requests.js', 'sharedarraybuffer.js', 'shared-memory-host.js', 'call-depth.js'];
if (!options.core) services.push('realm-constructors.js');
const required = options.files.length ? options.files : [...ladder, ...dynamic, ...services.map(name => join(here, '..', name))];
// The directory that answers a program's tinyscript:host requests, when it has one.
function repliesOf(file) {
    const directory = join(dirname(file), 'replies');
    return existsSync(directory) ? directory : null;
}
const tests = join(here, '..');
const scripts = new Set(['await-script.js', 'direct-eval.js', 'linked-generators.js'].map(name => join(tests, name)));
const sourceMode = file => scripts.has(resolve(file)) ? ['--script'] : [];
const reported = options.all ? readdirSync(tests).filter((name) => /\.(js|ts)$/.test(name)).sort().map((name) => join(tests, name)) : [];
const expected = new Map(readFileSync(join(here, 'expected-failures.txt'), 'utf8').split('\n')
    .filter((line) => line.trim() && !line.startsWith('#')).map((line) => {
        const [name, ...reason] = line.split(' ');
        return [name, reason.join(' ')];
    }));

const runtimeModule = await WebAssembly.compile(readFileSync(options.runtime));
const scratch = mkdtempSync(join(tmpdir(), 'wasm-host-'));

// What the engine prints for the program, as tinyscript run would print it; or why it failed.
async function hosted(file) {
    const image = join(scratch, `${basename(file)}.wasm`);
    const link = options.merged ? ['--link', options.runtime] : [];
    const compiled = spawnSync(options.tinyscript, ['compile', '--target', 'wasm', ...sourceMode(file), ...link, '--out', image, file], { encoding: 'utf8' });
    if (compiled.status !== 0) return { error: `compile: ${compiled.stderr.trim()}` };
    try {
        const engineModule = await WebAssembly.compile(readFileSync(image));
        const metadata = WebAssembly.Module.customSections(engineModule, 'tinyscript.metadata');
        if (options.merged && metadata.length !== 1) return { error: 'expected one tinyscript.metadata section' };
        if (WebAssembly.Module.customSections(engineModule, 'tinyscript.module').length)
            return { error: 'merged WebAssembly contains an embedded executable guest' };
        for (const name of ['tinyscript.bc', 'tinyscript.bc-positions']) {
            if (WebAssembly.Module.customSections(engineModule, name).length ||
                metadata.some(section => customSections(new Uint8Array(section), name).length))
                return { error: `WebAssembly program contains interpreter sidecar ${name}` };
        }
    } catch (error) {
        return { error: `WebAssembly validation: ${error.message}` };
    }
    if (options.wasmtime) {
        const replies = repliesOf(file);
        const run = spawnSync('uv', ['run', '--quiet', '--with', 'wasmtime==51.0.0', join(here, 'wasmtime-run.py'),
                                     ...(basename(file) === 'wasm-timer-settlement.js' ? ['--expect-timers'] : []),
                                     ...(!options.core && dirname(resolve(file)) === join(here, 'dynamic') ? ['--expect-dynamic'] : []),
                                     ...(options.stress ? ['--stress', String(options.stress)] : []),
                                     ...(replies ? ['--host-replies', replies] : []),
                                     ...(options.merged ? [image] : [options.runtime, image])],
                              { encoding: 'utf8' });
        return run.status === 0 ? { output: run.stdout } : { output: run.stdout, error: run.stderr.trim() || `exit ${run.status}` };
    }
    const runtime = await Runtime.load(options.merged ? readFileSync(image) : runtimeModule);
    if (!options.core && dirname(resolve(file)) === join(here, 'dynamic')) {
        const refused = await Runtime.load(options.merged ? readFileSync(image) : runtimeModule);
        refused.hostReplies = repliesOf(file);
        let attempts = 0, failure;
        refused.link = () => { attempts++; return 0; };
        try {
            if (options.merged) await refused.openMerged();
            else await refused.open(readFileSync(image));
            refused.call('main');
        } catch (error) { failure = error; }
        if (attempts !== 1 || refused.dynamicInstances.size || refused.dynamicCalls ||
            !/UNSUPPORTED: the host could not link/.test(failure?.message ?? ''))
            return { error: 'failed dynamic linking published or executed a callable' };
    }
    let output = '';
    runtime.onOutput = (text) => { output += text; };
    runtime.hostReplies = repliesOf(file);
    try {
        if (options.merged) await runtime.openMerged();
        else await runtime.open(readFileSync(image));
        if (options.stress) runtime.runtime.ta_wasm_host_stress(options.stress);
        if (runtime.program.main) {
            const text = resultText(runtime.call('main'));
            if (text) output += `${text}\n`;
        }
        if (basename(file) === '22-engine-builtins.js') await checkBuiltins(runtime);
        if (basename(file) === 'wasm-timer-settlement.js') checkTimers(runtime);
        if (basename(file) === '29-call-depth.js') {
            // A separate, deliberately constrained engine tests stack exhaustion without
            // relying on the machine's default stack size or reusing a trapped instance.
            const check = spawnSync(process.execPath, ['--stack-size=256', join(here, 'engine-stack-check.mjs'),
                options.runtime, image, ...(options.merged ? ['--merged'] : [])], { encoding: 'utf8', timeout: 30000 });
            if (check.status !== 0 || check.stdout !== 'ok constrained engine stack\n')
                throw new Error(`constrained engine stack: ${check.error?.message ?? (check.stderr.trim() || `exit ${check.status}`)}`);
        }
        if (basename(file) === '36-adaptive-collection.js') {
            for (let call = 0; call < 2; call++) {
                const again = runtime.call('main');
                if (again[0] !== 50332776 || again[1] !== 2952)
                    throw new Error('repeated transient uploads lost a shipment attachment');
            }
            for (let call = 0; call < 3; call++)
                if (runtime.call('capacity') !== 536)
                    throw new Error('collection lost an archive larger than half the fixed heap');
        }
        if (!options.core && dirname(resolve(file)) === join(here, 'dynamic') &&
            (!runtime.dynamicLinks || !runtime.dynamicCalls)) throw new Error('dynamic WASM callbacks were not invoked');
        return { output };
    } catch (error) {
        return { output, error: error.message };
    }
}

function native(file) {
    const replies = repliesOf(file);
    const run = spawnSync(options.tinyscript, ['run', ...sourceMode(file), ...(replies ? ['--host-replies', replies] : []), file], { encoding: 'utf8' });
    return run.status === 0 ? { output: run.stdout } : { error: run.stderr.trim() || `exit ${run.status}` };
}

let failed = 0;
const summary = { passed: 0, failed: 0, skipped: 0 };
for (const file of [...required, ...reported.filter((file) => !required.includes(file))]) {
    const counts = required.includes(file);
    const name = counts ? basename(file) : `tests/${basename(file)}`;
    const want = native(file);
    if (want.error) {
        if (counts) {
            console.log(`FAIL ${name}: native reference: ${want.error}`);
            failed++;
        }
        summary.skipped++;
        continue;
    }
    const got = await hosted(file);
    if (resolve(file) === join(tests, 'call-depth.js')) {
        // Its unbounded non-tail call runs before any output. Only the interpreter can
        // catch its own depth limit and continue with the rest of this program.
        const overflow = options.wasmtime ? 'tinyscript: engine stack overflow' : 'Maximum call stack size exceeded';
        if (got.error === overflow && got.output === '') {
            console.log(`ok ${name} (engine stack exhausted)`);
            summary.passed++;
        } else {
            console.log(`FAIL ${name}: expected engine stack exhaustion, got ${got.error ?? 'a result'}`);
            summary.failed++;
            failed++;
        }
        continue;
    }
    if (options.core && dirname(resolve(file)) === join(here, 'dynamic')) {
        // The core runtime compiles nothing at run time: the program must stop with its refusal.
        const refused = /UNSUPPORTED/.test(got.error ?? '') && /compiling at run time/.test(got.error ?? '');
        console.log(refused ? `ok ${basename(file)} (refused: compiling at run time)` : `FAIL ${basename(file)}: expected the core runtime's refusal, got ${got.error ?? 'a result'}`);
        if (refused) summary.passed++; else { summary.failed++; failed++; }
        continue;
    }
    // The catalog reports real elapsed milliseconds. Require its complete output and its real
    // minimum wait on both engines, not equality between two different wall-clock samples.
    const catalogOutput = (output) => {
        const match = /^loading catalog\ncatalog ready after (\d+) ms\n$/.exec(output ?? '');
        return match !== null && Number(match[1]) >= 250;
    };
    const passed = !got.error && (basename(file) === 'order-catalog.ts' ?
        catalogOutput(want.output) && catalogOutput(got.output) : got.output === want.output);
    const reason = expected.get(basename(file));
    if (passed) summary.passed++;
    else summary.failed++;
    if (!counts) {
        if (!passed) console.log(`  ${name}: ${got.error ?? 'output differs'}`);
        continue;
    }
    if (passed && reason === undefined) {
        console.log(`ok ${name}`);
    } else if (!passed && reason !== undefined) {
        console.log(`known ${name}: ${reason}`);
    } else if (passed) {
        failed++;
        console.log(`FIXED ${name}: passes now; remove its line from expected-failures.txt`);
    } else {
        failed++;
        console.log(`FAIL ${name}: ${got.error ?? 'output differs'}`);
        if (!got.error) console.log(`  expected: ${JSON.stringify(want.output)}\n  actual:   ${JSON.stringify(got.output)}`);
    }
}
rmSync(scratch, { recursive: true, force: true });
if (options.all) console.log(`all: ${summary.passed} passed, ${summary.failed} failed, ${summary.skipped} not run (tinyscript run fails)`);
process.exit(failed ? 1 : 0);
