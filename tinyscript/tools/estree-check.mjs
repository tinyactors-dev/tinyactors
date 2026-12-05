// The ESTree check (p1-estree): every test262 test that parses has the ESTree shape acorn gives it.
//
//   node tools/estree-check.mjs [--known FILE] ESTREE-TEST TEST262 [path...]
//
// ESTREE-TEST is build/estree-test (tests/estree.c), TEST262 the checkout. Paths are relative to
// test/ (directories or files); with none, every directory but staging. A test that expects a parse
// or early error is left out, and so is one acorn (corpus/vendor/acorn) cannot parse: there is no
// shape to compare. A test Tinyscript's grammar does not parse counts apart (test262/run.sh's
// concern, not the projection's). Every other test's JSON must equal acorn's, less what the
// projection does not write yet: locations, and the cooked values of literals and template
// elements (raw is compared). Prints each difference with the path to it; exits nonzero on one.
// With --known, the tests FILE lists (a path under test/, a tab, the reason: the grammar's tree, not
// the projection) may differ, and one that matches must leave the list.
import { execFileSync } from "node:child_process";
import { readFileSync, readdirSync, statSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import * as acorn from "../corpus/vendor/acorn@8.19.0/dist/acorn.mjs";

const argv = process.argv.slice(2);
const knownFile = argv[0] === "--known" ? argv.splice(0, 2)[1] : null;
const known = new Map((knownFile ? readFileSync(knownFile, "utf8").split("\n") : [])
    .filter((line) => line && !line.startsWith("#")).map((line) => line.split("\t")));
const [tool, test262, ...paths] = argv;
if (!tool || !test262) {
    console.error("usage: node tools/estree-check.mjs [--known FILE] ESTREE-TEST TEST262 [path...]");
    process.exit(2);
}
const root = join(test262, "test");

function walk(path, out) {
    if (statSync(path).isDirectory()) {
        for (const name of readdirSync(path).sort()) walk(join(path, name), out);
    } else if (path.endsWith(".js")) out.push(path);
    return out;
}

const files = [];
for (const path of paths.length ? paths : ["annexB", "built-ins", "harness", "intl402", "language"]) walk(join(root, path), files);

// What a test says of itself: its flags and whether it expects a parse or early error.
function metadata(text) {
    const front = /\/\*---([\s\S]*?)---\*\//.exec(text)?.[1] ?? "";
    const flags = /^flags:\s*\[(.*)\]/m.exec(front)?.[1].split(",").map((flag) => flag.trim()) ?? [];
    const negative = /^negative:\s*\n\s+phase:\s*(\w+)/m.exec(front)?.[1];
    return { module: flags.includes("module"), negative: negative === "parse" || negative === "early" };
}

// acorn's tree, as JSON, with what the projection does not write taken out.
function normalize(node) {
    if (Array.isArray(node)) return node.map(normalize);
    if (node === null || typeof node !== "object") return node;
    const out = {};
    for (const [key, value] of Object.entries(node)) {
        if (key === "start" || key === "end" || key === "loc" || key === "range") continue;
        if (node.type === "Literal" && (key === "value" || key === "bigint") && (typeof value !== "boolean" && value !== null || node.regex)) continue;
        if (node.type === "TemplateElement" && key === "value") {
            out.value = { raw: value.raw };
            continue;
        }
        out[key] = normalize(value);
    }
    return out;
}

// The first difference between two trees: a path and both sides, or null.
function difference(expected, actual, path) {
    if (expected === actual) return null;
    if (typeof expected !== "object" || typeof actual !== "object" || expected === null || actual === null ||
        Array.isArray(expected) !== Array.isArray(actual))
        return { path, expected, actual };
    if (Array.isArray(expected)) {
        if (expected.length !== actual.length) return { path: `${path}.length`, expected: expected.length, actual: actual.length };
        for (let index = 0; index < expected.length; ++index) {
            const found = difference(expected[index], actual[index], `${path}[${index}]`);
            if (found) return found;
        }
        return null;
    }
    if (expected.type !== actual.type) return { path: `${path}.type`, expected: expected.type, actual: actual.type };
    for (const key of new Set([...Object.keys(expected), ...Object.keys(actual)])) {
        const found = difference(expected[key], actual[key], `${path}.${key}`);
        if (found) return found;
    }
    return null;
}

const cases = [];
let negative = 0, unparsed = 0;
for (const file of files) {
    const text = readFileSync(file, "utf8");
    const meta = metadata(text);
    if (meta.negative) {
        ++negative;
        continue;
    }
    const module = meta.module || file.endsWith("_FIXTURE.js") && /\b(export|import)\b/.test(text);
    let expected;
    try {
        expected = normalize(acorn.parse(text, { ecmaVersion: "latest", sourceType: module ? "module" : "script" }));
    } catch {
        ++unparsed;
        continue;
    }
    cases.push({ file, module, expected });
}

const input = cases.map((test) => `${test.module ? "module" : "script"} ${test.file}\n`).join("");
const lines = execFileSync(tool, { input, maxBuffer: 1 << 30, encoding: "utf8" }).split("\n");
const results = new Map();
for (const line of lines) {
    const [file, kind, rest] = line.split("\t");
    if (file) results.set(file, { kind, rest });
}

let matched = 0, rejected = 0, listed = 0;
const failures = [], unlisted = [];
for (const test of cases) {
    const name = test.file.slice(root.length + 1);
    const result = results.get(test.file);
    const fail = (text) => known.has(name) ? ++listed : failures.push(text);
    if (!result) fail(`${name}: no result`);
    else if (result.kind === "error" && result.rest.startsWith("invalid")) ++rejected;
    else if (result.kind === "error") fail(`${name}: ${result.rest}`);
    else {
        let actual;
        try {
            actual = JSON.parse(result.rest);
        } catch (error) {
            fail(`${name}: not JSON: ${error.message}: ${result.rest.slice(0, 2000)}`);
            continue;
        }
        const found = difference(test.expected, actual, "Program");
        if (found) fail(`${name}: ${found.path}: expected ${JSON.stringify(found.expected)?.slice(0, 200)}, got ${JSON.stringify(found.actual)?.slice(0, 200)}`);
        else {
            ++matched;
            if (known.has(name)) unlisted.push(name);
        }
    }
}
for (const failure of failures) console.log(failure);
for (const name of unlisted) console.log(`${name}: matches; remove it from ${knownFile}`);
console.log(`estree: ${matched} match, ${failures.length} differ, ${listed} known to differ; ${rejected} not parsed by Tinyscript, ` +
            `${unparsed} not parsed by acorn, ${negative} negative`);
process.exit(failures.length || unlisted.length ? 1 : 0);
