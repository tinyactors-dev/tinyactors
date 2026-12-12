// Runs cases on Node.js (the oracle) and on Tinyscript, and compares their output line by line.
//
// A case is { id, suite, lang: 'js' | 'ts', tags, code, top? }: `code` is the statements of one
// block, which prints its checkpoints with print(...); `top`, when present, is declarations at
// module scope. A batch is one program holding many cases, each
// after a marker line and inside try/catch, so one process runs dozens of them; a case's output
// is the lines after its marker. When Tinyscript refuses or stops a batch, the cases it did not
// finish run again alone, so each divergence belongs to one case.

import { spawn } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const MARKER = '@@case ';

// What every program starts with: print and its value formatter, the same text on both engines.
// show() reaches no Proxy trap it can avoid and stops at depth 3.
export const PRELUDE = String.raw`
const print = (...values) => { console.log(values.map((v) => show(v, 0)).join(" ")); };
function show(v, depth) {
  try {
    switch (typeof v) {
      case "string": return JSON.stringify(v);
      case "number": return Object.is(v, -0) ? "-0" : String(v);
      case "bigint": return String(v) + "n";
      case "symbol": return v.toString();
      case "undefined": return "undefined";
      case "boolean": return String(v);
      case "function": return "fn";
    }
    if (v === null) return "null";
    if (depth > 2) return "...";
    if (Array.isArray(v)) {
      const parts = [];
      for (let i = 0; i < v.length && i < 20; i++) parts.push(i in v ? show(v[i], depth + 1) : "<hole>");
      return "[" + parts.join(",") + "]";
    }
    const tag = Object.prototype.toString.call(v);
    return tag + "{" + Object.keys(v).slice(0, 20).map((k) => k + ":" + show(v[k], depth + 1)).join(",") + "}";
  } catch (e) {
    return "<show " + (e && e.name) + ">";
  }
}
const ticks = async (n) => { for (let i = 0; i < n; i++) await null; return "<pending>"; };
`;

// TypeScript's view of the prelude: the same code, with the any types it needs to pass tsc.
const PRELUDE_TS = PRELUDE
    .replace('(...values) =>', '(...values: any[]): void =>')
    .replace('function show(v, depth)', 'function show(v: any, depth: number): string')
    .replace('const parts = [];', 'const parts: string[] = [];')
    .replace('async (n) =>', 'async (n: number): Promise<string> =>');

// One program for the cases, all of one language. A case's `oracle`, when present, is the code the
// oracle runs instead of `code`: TypeScript that Node.js's type stripping refuses (an enum, a
// parameter property) lowered by hand to what tsc emits, still valid TypeScript.
export function program(cases, oracle = false) {
    const lang = cases[0].lang;
    let text = lang === 'ts' ? PRELUDE_TS : PRELUDE;
    for (const c of cases) {
        // A case's `top` is module-scope declarations (names unique to the case) that must not throw.
        text += `${c.top ? `\n${c.top}` : ''}\nprint(${JSON.stringify(MARKER + c.id)});\ntry {\n${(oracle && c.oracle) || c.code}\n} catch (e) {\n  print("ERR:" + (e && (e as any).name));\n}\n`;
    }
    text += '\nexport {};\n';
    return lang === 'ts' ? text : text.replaceAll('(e as any)', 'e');
}

// Runs a command, killed after `timeout` milliseconds.
function exec(command, args, timeout) {
    return new Promise((resolve) => {
        const child = spawn(command, args, { stdio: ['ignore', 'pipe', 'pipe'] });
        const out = [], err = [];
        child.stdout.on('data', (d) => out.push(d));
        child.stderr.on('data', (d) => err.push(d));
        const timer = setTimeout(() => child.kill('SIGKILL'), timeout);
        child.on('close', (code, signal) => {
            clearTimeout(timer);
            resolve({ code, signal, stdout: Buffer.concat(out).toString(), stderr: Buffer.concat(err).toString() });
        });
    });
}

// The engines. Each runs one program file and returns {code, signal, stdout, stderr}.
export function engines({ tinyscript, oracle, runtime, node, scratch, timeout = 20000 }) {
    let serial = 0;
    const write = (text, extension) => {
        const path = join(scratch, `p${process.pid}-${serial++}${extension}`);
        writeFileSync(path, text);
        return path;
    };
    mkdirSync(scratch, { recursive: true });
    const list = oracle ? {
        oracle: (text, lang) => exec(oracle, [write(text, lang === 'ts' ? '.ts' : '.mjs')], timeout),
        tinyscript: (text, lang) => exec(tinyscript, [write(text, lang === 'ts' ? '.ts' : '.mjs')], timeout),
    } : {
        node: (text, lang) => exec(node, ['--no-warnings', '--unhandled-rejections=warn', write(text, lang === 'ts' ? '.mts' : '.mjs')], timeout),
        tinyscript: (text, lang) => exec(tinyscript, [write(text, lang === 'ts' ? '.ts' : '.mjs')], timeout),
    };
    if (runtime) {
        // Backend B: the program built with --target wasm, linked with the runtime, run on
        // Node.js's WebAssembly engine by tests/wasm-host/run.mjs.
        list['wasm-host'] = async (text, lang) => {
            const source = write(text, lang === 'ts' ? '.ts' : '.mjs');
            const image = source.replace(/\.\w+$/, '.wasm');
            const built = await exec(tinyscript, ['build', '--target', 'wasm', '--runtime', runtime.wasm, '-o', image, source], timeout);
            if (built.code !== 0) return built;
            return exec(node, [runtime.runner, image], timeout);
        };
    }
    return list;
}

// A run's output per case: id -> lines, and the cases the run did not reach the end of.
export function split(run, cases) {
    const lines = new Map();
    let current = null;
    for (const line of run.stdout.split('\n')) {
        // print() writes a string as JSON: the marker line is "@@case id" in quotes.
        if (line.startsWith('"' + MARKER)) {
            current = JSON.parse(line).slice(MARKER.length);
            lines.set(current, []);
        } else if (current !== null) {
            lines.get(current).push(line);
        }
    }
    // The last case printed may have been cut short by the process ending.
    const failed = run.code !== 0 || run.signal;
    const unfinished = new Set();
    cases.forEach((c, i) => {
        if (!lines.has(c.id)) unfinished.add(c.id);
        else if (failed && i === cases.length - 1) unfinished.add(c.id);
        else if (failed && !lines.has(cases[i + 1].id)) unfinished.add(c.id);
    });
    // A trailing empty line belongs to no case.
    for (const value of lines.values()) while (value.length && value[value.length - 1] === '') value.pop();
    return { lines, unfinished };
}

// Why an engine stopped, as one line, for a case it did not finish alone.
export function stopped(run) {
    if (run.signal) return `<stopped: ${run.signal}>`;
    const text = (run.stderr || run.stdout).split('\n').map((l) => l.trim()).filter(Boolean);
    const first = text.find((l) => /^tinyscript:|Error|error/.test(l)) ?? text[0] ?? `exit ${run.code}`;
    return `<exit ${run.code}: ${first.replace(/\/[^\s:]*\/p\d+-\d+\.\w+/g, 'FILE')}>`;
}

// Runs the cases on each engine in batches of `size`, with `jobs` processes at once.
// Returns [{ case, outputs: { engine: lines } }].
export async function compare(cases, { engines: list, size, jobs, onProgress }) {
    const groups = [];
    for (const lang of ['js', 'ts']) {
        const ofLang = cases.filter((c) => c.lang === lang);
        for (let i = 0; i < ofLang.length; i += size) groups.push(ofLang.slice(i, i + size));
    }
    const results = new Map(cases.map((c) => [c.id, { case: c, outputs: {} }]));
    const tasks = [];
    for (const group of groups) {
        for (const [name, run] of Object.entries(list)) tasks.push(() => runGroup(name, run, group, results));
    }
    let next = 0, done = 0;
    await Promise.all(Array.from({ length: jobs }, async () => {
        while (next < tasks.length) {
            await tasks[next++]();
            onProgress?.(++done, tasks.length);
        }
    }));
    return [...results.values()];
}

async function runGroup(name, run, group, results) {
    const output = await run(program(group, name === 'node'), group[0].lang);
    const { lines, unfinished } = split(output, group);
    for (const c of group) {
        if (!unfinished.has(c.id)) results.get(c.id).outputs[name] = lines.get(c.id);
    }
    // Alone, each unfinished case gives its own output, or the reason the engine stopped.
    for (const c of group.filter((c) => unfinished.has(c.id))) {
        const alone = await run(program([c], name === 'node'), c.lang);
        const own = split(alone, [c]);
        const got = own.lines.get(c.id) ?? [];
        results.get(c.id).outputs[name] = own.unfinished.has(c.id) ? [...got, stopped(alone)] : got;
    }
}

// The first line where two outputs differ: [index, expected, actual], or null when they agree.
// same(expected, actual), when given, decides lines that are not identical (a suite's tolerance).
export function firstDifference(expected, actual, same) {
    const n = Math.max(expected.length, actual.length);
    for (let i = 0; i < n; i++) {
        if (expected[i] === actual[i]) continue;
        if (!(same && expected[i] !== undefined && actual[i] !== undefined && same(expected[i], actual[i])))
            return [i, expected[i] ?? '<no line>', actual[i] ?? '<no line>'];
    }
    return null;
}
