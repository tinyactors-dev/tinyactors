#!/usr/bin/env node
// The differential tester: runs generated cases on Node.js and on Tinyscript and reports every
// case whose output differs, with its program and both outputs. Every case is a function of the
// seed and its index, so a divergence is reproduced by --seed S --repro ID.
//
//   node tools/differential/run.mjs [--suite proxy|mutations|builtins|grammar|grammar-js|grammar-ts|async|classes|protocols|ts|totality|all] [--seed N]
//        [--count N] [--full] [--build DIR] [--wasm-host] [--jobs N] [--filter REGEX]
//        [--repro ID] [--batch N] [--json FILE] [--show N]

import { execFileSync } from 'node:child_process';
import { mkdirSync, writeFileSync, existsSync } from 'node:fs';
import { cpus } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { compare, firstDifference, program } from './harness.mjs';
import { stride } from './prng.mjs';
import * as proxy from './proxy-sweep.mjs';
import * as mutations from './object-mutations.mjs';
import * as builtins from './builtins-matrix.mjs';
import * as grammar from './grammar.mjs';
import * as asyncControl from './async-control.mjs';
import * as classes from './classes-mop.mjs';
import * as protocols from './protocols-mutation.mjs';
import * as tsParity from './ts-parity.mjs';
import * as loweringTotality from './lowering-totality.mjs';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '../..');
const SUITES = { proxy, mutations, builtins, grammar, async: asyncControl, classes, protocols, ts: tsParity, totality: loweringTotality };
// Each suite's share of --count: the smoke pass (~400 cases) and --full (~6,000, every case of
// async, protocols, ts, and totality but a share of the larger products).
const SHARE = { proxy: 0.14, mutations: 0.09, builtins: 0.11, grammar: 0.12, async: 0.14, classes: 0.18, protocols: 0.09, ts: 0.05, totality: 0.08 };

const { values: options } = parseArgs({
    options: {
        suite: { type: 'string', default: 'all' },
        seed: { type: 'string', default: '1' },
        count: { type: 'string' },
        full: { type: 'boolean', default: false },
        build: { type: 'string', default: 'build' },
        'oracle-build': { type: 'string' },
        'wasm-host': { type: 'boolean', default: false },
        jobs: { type: 'string', default: String(Math.max(1, Math.floor(cpus().length / 2))) },
        filter: { type: 'string' },
        repro: { type: 'string' },
        batch: { type: 'string', default: '25' },
        json: { type: 'string' },
        show: { type: 'string', default: '40' },
    },
});

const seed = Number(options.seed);
const build = resolve(ROOT, options.build);
const tinyscript = join(build, 'tinyscript');
if (!existsSync(tinyscript)) {
    console.error(`diff-test: no ${tinyscript}: build it first (mise run build --build ${options.build})`);
    process.exit(2);
}
const oracle = options['oracle-build'] ? join(resolve(ROOT, options['oracle-build']), 'tinyscript') : null;
if (oracle && !existsSync(oracle)) {
    console.error(`diff-test: no ${oracle}: build it first`);
    process.exit(2);
}
const oracleName = oracle ? 'oracle' : 'node';

// The cases: one by --repro, else each suite's share of the count, spread over its product.
function select() {
    if (options.repro) {
        const [suite, index] = options.repro.split(':');
        if (!SUITES[suite]) throw new Error(`--repro ${options.repro}: no suite ${suite}`);
        return [SUITES[suite].make(Number(index), seed)];
    }
    const names = options.suite === 'all' ? Object.keys(SUITES) : options.suite.split(',');
    const total = Number(options.count ?? (options.full ? 6000 : 400));
    const filter = options.filter ? new RegExp(options.filter) : null;
    const cases = [];
    for (const name of names) {
        // grammar-js and grammar-ts are the grammar suite's cases of one language.
        const suite = SUITES[name] ?? (/^grammar-(js|ts)$/.test(name) ? SUITES.grammar : null);
        if (!suite) throw new Error(`--suite: no suite ${name} (${Object.keys(SUITES).join(', ')}, grammar-js, grammar-ts, all)`);
        const count = names.length === 1 ? total : Math.round(total * (SHARE[name] ?? SHARE.grammar / 2));
        // The filter sees 'proxy:12 proxy target=array trap=get ...', as the report prints a case.
        const matches = (c) => (!SUITES[name] ? c.suite === name : true) &&
            (!filter || filter.test(`${c.id} ${c.suite} ${Object.entries(c.tags).map(([k, v]) => `${k}=${v}`).join(' ')}`));
        const size = suite.size();
        if (Number.isFinite(size)) {
            // A filter narrows the product first, so the sample is spread over the matching cases.
            const pool = filter ? Array.from({ length: size }, (_, i) => i).filter((i) => matches(suite.make(i, seed))) : null;
            for (const at of stride(pool ? pool.length : size, count, seed + ':' + name)) cases.push(suite.make(pool ? pool[at] : at, seed));
        } else {
            for (let index = 0, taken = 0; taken < count && index < count * 50; index++) {
                const c = suite.make(index, seed);
                if (matches(c)) { cases.push(c); taken++; }
            }
        }
    }
    return cases;
}

// The oracle's known defects (each suite's oracleDefects): a probe, run once on this Node.js, says
// whether this oracle has the defect; the cases a present defect applies to are skipped and counted,
// never compared, so the tester reports no false divergence and skips nothing once Node.js is fixed.
// A probe may be a promise (an async protocol's defect), whose fulfilment is the answer.
const suiteOf = (c) => SUITES[c.id.split(':')[0]];
const defects = oracle ? [] : Object.values(SUITES).flatMap((suite) => suite.oracleDefects ?? []);
const probed = defects.length ? JSON.parse(execFileSync(process.execPath,
    ['--no-warnings', '--input-type=module', '-e', `console.log(JSON.stringify(await Promise.all([${defects.map((d) => `(async () => { try { return !!(await (${d.probe})); } catch { return false; } })()`).join(', ')}])))`],
    { encoding: 'utf8' })) : [];
const present = defects.filter((_, i) => probed[i]);
const skipped = new Map(); // reason -> count
const cases = select().filter((c) => {
    const defect = present.find((d) => d.applies(c));
    if (defect) skipped.set(defect.why, (skipped.get(defect.why) ?? 0) + 1);
    return !defect;
});
const list = (await import('./harness.mjs')).engines({
    tinyscript, oracle, node: process.execPath, scratch: join(build, 'differential'),
    runtime: options['wasm-host'] ? { wasm: join(build, 'tinyscript-runtime.wasm'), runner: join(ROOT, 'tests/wasm-host/run.mjs') } : null,
});
if (options['wasm-host'] && !existsSync(join(build, 'tinyscript-runtime.wasm'))) {
    console.error(`diff-test: no ${build}/tinyscript-runtime.wasm: mise run wasm-host:build --build ${options.build}`);
    process.exit(2);
}

const started = Date.now();
const results = await compare(cases, {
    engines: list, size: options.repro ? 1 : Number(options.batch), jobs: Number(options.jobs),
    onProgress: (done, all) => { if (process.stderr.isTTY) process.stderr.write(`\r${done}/${all} batches`); },
});
if (process.stderr.isTTY) process.stderr.write('\n');

// Divergences: each engine against the oracle (Node.js, or an uncached Tinyscript build).
const counts = {};
const divergences = [];
for (const r of results) {
    const row = (counts[r.case.suite] ??= { cases: 0, passed: 0, diverged: 0 });
    row.cases++;
    // A suite may normalize what ECMA-262 leaves to the implementation in the oracle's lines, and
    // compare a line with a tolerance it documents (suite.normalizeOracle, suite.same).
    const suite = suiteOf(r.case);
    const expected = (r.outputs[oracleName] ?? []).map((line) => !oracle && suite.normalizeOracle ? suite.normalizeOracle(line) : line);
    let same = true;
    for (const engine of Object.keys(list).filter((e) => e !== oracleName)) {
        const actual = r.outputs[engine] ?? [];
        const difference = firstDifference(expected, actual, oracle ? null : suite.same);
        if (difference) {
            same = false;
            divergences.push({ id: r.case.id, suite: r.case.suite, engine, tags: r.case.tags, difference, expected, actual, case: r.case });
        }
    }
    if (same) row.passed++; else row.diverged++;
}

const shown = options.repro ? Infinity : Number(options.show);
divergences.slice(0, shown).forEach((d) => {
    console.log(`\n== ${d.id} (${d.engine}) ${Object.entries(d.tags).map(([k, v]) => `${k}=${v}`).join(' ')}`);
    console.log(`   line ${d.difference[0]}: ${oracleName} ${d.difference[1]}`);
    console.log(`   ${' '.repeat(String(d.difference[0]).length + 6)}${d.engine} ${d.difference[2]}`);
    if (options.repro) {
        console.log('-- program --');
        console.log(program([d.case]));
        console.log(`-- ${oracleName} --`);
        console.log(d.expected.join('\n'));
        console.log(`-- ${d.engine} --`);
        console.log(d.actual.join('\n'));
    }
});
if (divergences.length > shown) console.log(`\n... and ${divergences.length - shown} more (--json FILE lists them all)`);

console.log(`\ndiff-test: seed ${seed}, ${cases.length} cases, ${((Date.now() - started) / 1000).toFixed(1)} s`);
for (const [suite, row] of Object.entries(counts)) {
    console.log(`  ${suite.padEnd(11)} ${String(row.cases).padStart(5)} cases ${String(row.passed).padStart(5)} passed ${String(row.diverged).padStart(5)} diverged`);
}
for (const [why, count] of skipped) console.log(`  skipped ${count} case(s): this Node.js ${process.version} ${why}`);
if (divergences.length && !options.repro) console.log(`reproduce one: --seed ${seed} --repro ${divergences[0].id}`);

if (options.json) {
    mkdirSync(dirname(resolve(options.json)), { recursive: true });
    writeFileSync(options.json, JSON.stringify({
        seed, counts, skipped: Object.fromEntries(skipped),
        divergences: divergences.map(({ case: c, ...d }) => ({ ...d, code: c.code, lang: c.lang })),
    }, null, 1));
}
process.exit(divergences.length ? 1 : 0);
