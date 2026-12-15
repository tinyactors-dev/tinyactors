// The erasable subset of TypeScript's conformance tests, run by Tinyscript and by Node.
//
// For each single-file test (.ts, not .d.ts, no @filename) under the fetched
// tests/cases/conformance (typescript-suite/fetch.sh), tsc type-checks the file alone with
// --erasableSyntaxOnly, --strict, target ES2022 and the ES2023 and DOM libraries, the test's own
// // @option directives ignored. A file with any diagnostic is left out: what remains is valid
// erasable TypeScript. Each remaining file is emitted by tsc (transpileModule, the same options)
// and run by Node, and run by Tinyscript (`tinyscript run`, with --script when the file is no
// module); the two are compared by exit status and stdout.
//
// Verdicts, one line per file in OUT/results.tsv (path, verdict, detail):
//   same       both ran to the same exit status and stdout
//   refused    Node ran it; Tinyscript refused it at compile time (UNSUPPORTED, a syntax error
//              that tsc does not give, a LIMIT) or at run time with "unsupported"
//   differs    Node ran it; Tinyscript ran it to a different exit status or stdout
//   node-fails Node's run of tsc's output failed (a test of an error); Tinyscript's is recorded
// and OUT/summary.txt counts them.
//
// Usage: node typescript-suite/run.mjs --typescript LIB/typescript.js --tinyscript BINARY
//          --root CONFORMANCE_DIR --out DIR [--only SUBSTRING]
import { createRequire } from "node:module";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";

const argv = process.argv.slice(2);
const option = (name, fallback) => {
    const at = argv.indexOf(name);
    return at >= 0 ? argv[at + 1] : fallback;
};
const require = createRequire(import.meta.url);
const ts = require(path.resolve(option("--typescript")));
const tinyscript = path.resolve(option("--tinyscript"));
const root = path.resolve(option("--root"));
const out = path.resolve(option("--out"));
const only = option("--only", "");
fs.mkdirSync(path.join(out, "work"), { recursive: true });

const options = {
    target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext, moduleResolution: ts.ModuleResolutionKind.Bundler,
    strict: true, erasableSyntaxOnly: true, noEmit: true, skipLibCheck: true, types: [],
    lib: ["lib.es2023.d.ts", "lib.dom.d.ts"],
};
const emitOptions = { ...options, noEmit: false };

// One compiler host for every file, its library files parsed once.
const host = ts.createCompilerHost(options);
const parsed = new Map();
const getSourceFile = host.getSourceFile.bind(host);
host.getSourceFile = (name, version, onError, create) => {
    if (!name.includes("/lib.")) return getSourceFile(name, version, onError, create);
    if (!parsed.has(name)) parsed.set(name, getSourceFile(name, version, onError, create));
    return parsed.get(name);
};

function files(directory) {
    const found = [];
    for (const entry of fs.readdirSync(directory, { withFileTypes: true })) {
        const full = path.join(directory, entry.name);
        if (entry.isDirectory()) found.push(...files(full));
        else if (entry.name.endsWith(".ts") && !entry.name.endsWith(".d.ts")) found.push(full);
    }
    return found;
}

function run(command, args, cwd) {
    const result = spawnSync(command, args, { cwd, encoding: "utf8", timeout: 20000, maxBuffer: 1 << 24 });
    return { status: result.status ?? -1, stdout: result.stdout ?? "", stderr: result.stderr ?? "" };
}

const counts = {};
const lines = [];
const all = files(root).sort().filter((file) => file.includes(only));
for (const file of all) {
    const relative = path.relative(root, file);
    const text = fs.readFileSync(file, "utf8");
    if (/^\s*\/\/\s*@filename/im.test(text)) continue;
    const program = ts.createProgram([file], options, host);
    const source = program.getSourceFile(file);
    const diagnostics = [...program.getOptionsDiagnostics(), ...program.getSyntacticDiagnostics(source),
        ...program.getSemanticDiagnostics(source)];
    if (diagnostics.length) {
        counts["tsc-rejects"] = (counts["tsc-rejects"] ?? 0) + 1;
        continue;
    }
    const module = ts.isExternalModule(source);
    const id = relative.replace(/[\/.]/g, "_");
    const work = path.join(out, "work", id);
    fs.mkdirSync(work, { recursive: true });
    const emitted = ts.transpileModule(text, { compilerOptions: emitOptions }).outputText;
    const script = path.join(work, module ? "main.mjs" : "main.cjs");
    fs.writeFileSync(script, emitted);
    fs.writeFileSync(path.join(work, "main.ts"), text);
    const node = run(process.execPath, [script], work);
    const tiny = run(tinyscript, module ? ["run", "main.ts"] : ["run", "--script", "main.ts"], work);
    const first = (tiny.stderr.split("\n").find((line) => line.trim()) ?? "").slice(0, 200);
    let verdict;
    if (node.status !== 0) verdict = "node-fails";
    else if (tiny.status === node.status && tiny.stdout === node.stdout) verdict = "same";
    else if (tiny.status !== 0 && /outside the supported profile|syntax error|unsupported|exceed|LIMIT|could not compile/.test(first))
        verdict = "refused";
    else verdict = "differs";
    counts[verdict] = (counts[verdict] ?? 0) + 1;
    const detail = verdict === "same" ? "" : verdict === "differs" ?
        `status ${tiny.status} vs ${node.status}; ${first || JSON.stringify(tiny.stdout.slice(0, 80))} vs ${JSON.stringify(node.stdout.slice(0, 80))}` : first;
    lines.push(`${relative}\t${verdict}\t${detail.replace(/[\t\n]/g, " ")}`);
    if (verdict === "same") fs.rmSync(work, { recursive: true, force: true });
}
fs.writeFileSync(path.join(out, "results.tsv"), lines.join("\n") + "\n");
const summary = Object.entries(counts).sort().map(([key, value]) => `${key}\t${value}`).join("\n");
fs.writeFileSync(path.join(out, "summary.txt"), summary + "\n");
console.log(summary);
