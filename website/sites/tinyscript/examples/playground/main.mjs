// The playground's measuring code, run in Node.js: every curated demo
// (demos.mjs) and every benchmark workload (workloads.json) in each engine
// of engines.mjs beside V8's result, plus an endless loop that each engine
// must stop. The default engines must agree with V8; an extra engine's
// failure is printed, as the page shows it. Prints what output.txt holds;
// the times differ every run, so they are not printed.
//
//   node main.mjs

import { readFile } from 'node:fs/promises';
import { inThisEngine } from './bench.mjs';
import { demos } from './demos.mjs';
import { engines } from './engines.mjs';

const { workloads } = JSON.parse(await readFile(new URL('./workloads.json', import.meta.url), 'utf8'));
const wasi = await readFile(new URL(import.meta.resolve('quickjs-wasi/quickjs.wasm')));
const ngWASM = await readFile(new URL(import.meta.resolve('@jitl/quickjs-ng-wasmfile-release-sync/wasm')));
const djsWASM = await readFile(new URL(import.meta.resolve('@earendil-works/djs/wasm/djs.wasm')));
const tinyscriptPath = process.env.TINYSCRIPT_WASM || new URL('../../build/site/examples/playground/tinyscript.wasm', import.meta.url);
const tinyscript = await readFile(tinyscriptPath);
const made = await Promise.all(engines.map((engine) => engine.make({ wasi, ngWASM, djsWASM, tinyscript })));

function summarize(value) {
  if (value && typeof value === 'object' && value.kind === 'image') {
    const hex = (Number(value.checksum) >>> 0).toString(16).padStart(8, '0');
    return `${value.width}x${value.height}:0x${hex}`;
  }
  return JSON.stringify(value);
}

let disagreed = 0;
for (const program of [...demos, ...workloads]) {
  const v8 = (await inThisEngine(program.source, 1)).result;
  const differ = [];
  for (const [i, engine] of engines.entries()) {
    let result;
    try {
      ({ result } = await made[i].run(program.source, { runs: 1, deadline: 30000 }));
    } catch (error) {
      result = `${error.message}`;
    }
    if (JSON.stringify(result) === JSON.stringify(v8)) continue;
    differ.push(`${engine.id}: ${summarize(result)}`);
    if (!engine.extra) disagreed++;
  }
  console.log(`${program.id}: ${summarize(v8)}${differ.length ? ` (${differ.join(', ')})` : ''}`);
}

// A program that never ends is stopped by each engine's bound.
for (const [i, engine] of engines.entries()) {
  try {
    await made[i].run('export function main() { while (true) {} }', { runs: 1, deadline: 200 });
    console.log(`endless loop in ${engine.id}: not stopped`);
    disagreed++;
  } catch {
    console.log(`endless loop in ${engine.id}: stopped`);
  }
}
process.exitCode = disagreed ? 1 : 0;
