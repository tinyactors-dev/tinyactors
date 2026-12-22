// The suites harness (mise run suites): test programs of zod, xstate, @xstate/store and Pi on three
// engines in one Node.js process, each against the same Node.js host (host.mjs): quickjs-wasi,
// Tinyscript interpreted (Backend A on tinyscript-interpreter.wasm) and Tinyscript compiled ahead of
// time (Backend B, --target wasm, linked with the runtime). A program is replay data compiled
// by tests/transcripts/compile.xq: each module's Tinyscript text by path and its JavaScript by flat
// name, and the output the transcript expects.
//
//   node tools/suites/run.mjs --build build [--engines quickjs,interpreted,wasm-host] [--split]
//        [--json FILE] [--filter REGEX] [--echo] DATA.cbor...
//
// For each program it builds the two Tinyscript images with the CLI (a directory holding the
// program's own texts, the vendored packages linked in), runs main on each engine, and prints a row:
// passed (the output is the transcript's), differs, or the error, with the run's milliseconds. The
// table ends with each library's programs and test cases passed per engine. --json writes it all.

import { execFile } from 'node:child_process';
import { mkdirSync, readFileSync, readdirSync, realpathSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { cpus } from 'node:os';
import { basename, dirname, join, relative, resolve } from 'node:path';
import { promisify } from 'node:util';
import { decode } from './cbor.mjs';
import { runInterpreted, runQuickJS, runWASMHost } from './engines.mjs';
import { NodeHost } from './host.mjs';

const ROOT = resolve(dirname(new URL(import.meta.url).pathname), '../..');
const ENGINES = ['quickjs', 'interpreted', 'wasm-host'];

function options(argv) {
    const parsed = { build: 'build', engines: ENGINES, json: null, filter: null, split: false, echo: false, files: [] };
    for (let i = 0; i < argv.length; i++) {
        const flag = argv[i];
        if (flag === '--build') parsed.build = argv[++i];
        else if (flag === '--engines') parsed.engines = argv[++i].split(',');
        else if (flag === '--json') parsed.json = argv[++i];
        else if (flag === '--filter') parsed.filter = new RegExp(argv[++i]);
        else if (flag === '--split') parsed.split = true;
        else if (flag === '--echo') parsed.echo = true;
        else parsed.files.push(flag);
    }
    for (const engine of parsed.engines) if (!ENGINES.includes(engine)) throw new Error(`no engine ${engine}`);
    return parsed;
}

export function library(name) {
    if (name.startsWith('zod-')) return 'zod';
    if (name.startsWith('xstate-store')) return '@xstate/store';
    if (name.startsWith('xstate-')) return 'xstate';
    if (name.startsWith('pi-')) return 'pi';
    return name.replace(/-.*/, '');
}

// The test cases a vitest run passed and ran, from its summary line ("Tests  2 failed | 5 passed (7)").
export function cases(output) {
    const line = output.split('\n').reverse().find((l) => l.startsWith('Tests  '));
    if (!line) return { passed: 0, total: 0 };
    return { passed: Number(/(\d+) passed/.exec(line)?.[1] ?? 0), total: Number(/\((\d+)\)\s*$/.exec(line)?.[1] ?? 0) };
}

const run = promisify(execFile);

// The module a program's main is: the vitest runner, the entry's export the transcript names, or
// (no export) a main that returns nothing once the entry has been evaluated.
function entryText(data, specifier) {
    if (data.export == null) return `import "${specifier}";\nexport function main() {}\n`;
    return `import { ${data.export} as entry } from "${specifier}";\nexport function main() { return entry(); }\n`;
}

// The program's directory for the CLI: its own texts at their paths, the runner (or a module
// re-exporting the entry's export as main) as index.js, and the vendored packages and their
// node_modules links as the checkout has them.
function programDirectory(work, data) {
    const directory = join(work, data.name);
    rmSync(directory, { recursive: true, force: true });
    for (const [, path, text] of data.sources) {
        if (path.startsWith('corpus/vendor/') || path.startsWith('corpus/node_modules/')) continue;
        const file = join(directory, path === 'runner.js' ? 'index.js' : path);
        mkdirSync(dirname(file), { recursive: true });
        writeFileSync(file, text);
    }
    const entry = data.sources[0][1];
    mkdirSync(directory, { recursive: true }); /* An entry in corpus/vendor leaves it empty so far. */
    if (entry !== 'runner.js') writeFileSync(join(directory, 'index.js'), entryText(data, `./${entry}`));
    mkdirSync(join(directory, 'corpus'), { recursive: true });
    symlinkSync(join(ROOT, 'corpus', 'vendor'), join(directory, 'corpus', 'vendor'));
    if (data.packages?.length) packageLinks(join(directory, 'corpus', 'node_modules'), data.packages);
    else symlinkSync(join(ROOT, 'corpus', 'node_modules'), join(directory, 'corpus', 'node_modules'));
    return directory;
}

// The checkout's node_modules, but a package the transcript redirects ("xstate" to its vendored
// development build, which the published package's exports do not name) is a folder of its own: a
// package.json whose exports are the transcript's files, and links to the vendored package's files.
function packageLinks(modules, packages) {
    const name = (specifier) => specifier.split('/').slice(0, specifier.startsWith('@') ? 2 : 1).join('/');
    const redirected = new Map();
    for (const [specifier, path] of packages) {
        const exports = redirected.get(name(specifier)) ?? {};
        exports[`.${specifier.slice(name(specifier).length)}`] = path;
        redirected.set(name(specifier), exports);
    }
    const source = join(ROOT, 'corpus', 'node_modules');
    const entries = (folder) => readdirSync(join(source, folder)).map((entry) => join(folder, entry))
        .flatMap((entry) => entry.startsWith('@') && !entry.includes('/') ? entries(entry) : [entry]);
    for (const entry of entries('')) {
        mkdirSync(dirname(join(modules, entry)), { recursive: true });
        if (!redirected.has(entry)) { symlinkSync(join(source, entry), join(modules, entry)); continue; }
        const vendored = realpathSync(join(source, entry));
        const folder = join(modules, entry);
        mkdirSync(folder);
        for (const file of readdirSync(vendored)) if (file !== 'package.json') symlinkSync(join(vendored, file), join(folder, file));
        const published = JSON.parse(readFileSync(join(vendored, 'package.json'), 'utf8'));
        const exports = Object.fromEntries(Object.entries(redirected.get(entry))
            .map(([subpath, path]) => [subpath, `./${relative(vendored, join(ROOT, path))}`]));
        writeFileSync(join(folder, 'package.json'), JSON.stringify({ name: published.name, version: published.version, type: published.type, exports }));
    }
}

async function buildImage(cli, directory, target, extra = []) {
    const out = `${directory}.${target}.wasm`;
    const started = performance.now();
    try {
        await run(cli, ['build', '--target', target, ...extra, '-o', out, directory], { maxBuffer: 1 << 24 });
    } catch (error) {
        const text = `${error.stderr ?? ''}${error.stdout ?? ''}`.trim().split('\n').find((l) => l.trim()) ?? error.message;
        return { error: `build: ${text.replace(/^tinyscript: /, '')}`, milliseconds: performance.now() - started };
    }
    return { bytes: readFileSync(out), milliseconds: performance.now() - started };
}

// Many async jobs, n at a time, results in order.
async function pool(items, n, job) {
    const results = new Array(items.length);
    let next = 0;
    await Promise.all(Array.from({ length: Math.min(n, items.length) }, async () => {
        while (next < items.length) { const index = next++; results[index] = await job(items[index]); }
    }));
    return results;
}

function cell(outcome) {
    if (!outcome) return '-';
    const time = outcome.milliseconds === undefined ? '' : ` ${outcome.milliseconds.toFixed(0)} ms`;
    return `${outcome.status}${time}`;
}

async function main() {
    const opts = options(process.argv.slice(2));
    const build = resolve(ROOT, opts.build);
    const cli = join(build, 'tinyscript');
    const work = join(build, 'suites');
    mkdirSync(work, { recursive: true });
    const programs = opts.files.map((file) => ({ file, data: decode(readFileSync(file)) }))
        .filter(({ data }) => !opts.filter || opts.filter.test(data.name));
    const wants = (engine) => opts.engines.includes(engine);
    const interpreter = wants('interpreted') ? await WebAssembly.compile(readFileSync(join(build, 'tinyscript-interpreter.wasm'))) : null;
    const runtime = wants('wasm-host') && opts.split ? await WebAssembly.compile(readFileSync(join(build, 'tinyscript-runtime.wasm'))) : null;
    const quickjs = wants('quickjs') ? await WebAssembly.compile(readFileSync(join(ROOT, 'corpus/vendor/quickjs-wasi@3.6.2/quickjs.wasm'))) : null;

    // The images, built in parallel.
    const images = await pool(programs, Math.max(1, cpus().length), async ({ data }) => {
        const directory = programDirectory(work, data);
        return {
            bytecode: wants('interpreted') ? await buildImage(cli, directory, 'bytecode') : null,
            wasmHost: wants('wasm-host') ? await buildImage(cli, directory, 'wasm', opts.split ? ['--no-link'] : []) : null,
        };
    });

    const rows = [];
    for (const [index, { data }] of programs.entries()) {
        const row = { name: data.name, library: library(data.name), expected: cases(data.stdout ?? ''), engines: {} };
        const attempt = async (engine, go) => {
            const host = new NodeHost({ echo: opts.echo });
            const started = performance.now();
            let outcome;
            try {
                outcome = await go(host);
            } catch (error) {
                outcome = { error: `harness: ${error.message}` };
            }
            const milliseconds = performance.now() - started;
            host.dispose();
            const output = host.output;
            const status = outcome.error ? (output === data.stdout ? 'error' : 'failed') : output === data.stdout ? 'passed' : 'differs';
            row.engines[engine] = { status, milliseconds, error: outcome.error, cases: cases(output), output: status === 'passed' ? undefined : output };
        };
        if (wants('quickjs')) {
            const modules = new Map(data.sources.map(([name, , , javascript]) => [name, javascript]));
            let entry = data.sources[0][0];
            if (data.sources[0][1] !== 'runner.js') { modules.set('index.js', entryText(data, `./${entry}`)); entry = 'index.js'; }
            await attempt('quickjs', (host) => runQuickJS(quickjs, modules, entry, host));
        }
        const { bytecode, wasmHost } = images[index];
        if (bytecode) {
            if (bytecode.error) row.engines.interpreted = { status: 'refused', error: bytecode.error, cases: { passed: 0, total: 0 } };
            else await attempt('interpreted', (host) => runInterpreted(interpreter, bytecode.bytes, host));
            row.engines.interpreted.build = bytecode.milliseconds;
        }
        if (wasmHost) {
            if (wasmHost.error) row.engines['wasm-host'] = { status: 'refused', error: wasmHost.error, cases: { passed: 0, total: 0 } };
            else {
                const module = await WebAssembly.compile(wasmHost.bytes);
                await attempt('wasm-host', (host) => (opts.split ? runWASMHost(runtime, wasmHost.bytes, host) : runWASMHost(module, null, host)));
            }
            row.engines['wasm-host'].build = wasmHost.milliseconds;
        }
        rows.push(row);
        const cells = opts.engines.map((engine) => cell(row.engines[engine]).padEnd(18)).join(' ');
        const why = opts.engines.map((engine) => row.engines[engine]).find((e) => e && e.status !== 'passed');
        console.log(`${data.name.padEnd(44)} ${cells}${why?.error ? `  ${why.error.slice(0, 120)}` : ''}`);
    }

    // Each library's totals, per engine.
    const libraries = {};
    for (const row of rows) {
        const entry = libraries[row.library] ??= { programs: 0, cases: row.expected.total * 0, engines: {} };
        entry.programs++;
        entry.cases += row.expected.total;
        for (const engine of opts.engines) {
            const totals = entry.engines[engine] ??= { programs: 0, cases: 0, milliseconds: 0 };
            const outcome = row.engines[engine];
            if (!outcome) continue;
            if (outcome.status === 'passed') totals.programs++;
            totals.cases += outcome.status === 'passed' ? outcome.cases.passed : 0;
            totals.milliseconds += outcome.milliseconds ?? 0;
        }
    }
    console.log('');
    console.log(`${'library'.padEnd(16)} ${opts.engines.map((e) => e.padEnd(30)).join(' ')}`);
    for (const [name, entry] of Object.entries(libraries)) {
        const cells = opts.engines.map((engine) => {
            const t = entry.engines[engine];
            return `${t.programs}/${entry.programs} files ${t.cases}/${entry.cases} tests ${t.milliseconds.toFixed(0)} ms`.padEnd(30);
        });
        console.log(`${name.padEnd(16)} ${cells.join(' ')}`);
    }
    if (opts.json) {
        writeFileSync(opts.json, `${JSON.stringify({
            date: new Date().toISOString(), node: process.version, engines: opts.engines,
            mode: opts.split ? 'split' : 'linked', libraries, programs: rows,
        }, null, 1)}\n`);
    }
}

main().catch((error) => { console.error(error); process.exit(1); });
