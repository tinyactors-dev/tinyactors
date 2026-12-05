// The playground's measuring code, run in Node.js: every workload's main()
// in QuickJS (the WebAssembly build the page loads, as Node.js's variant)
// and in V8, which must agree on the result. Prints each workload's
// result, which output.txt holds; the times differ every run, so they are
// not printed.
//
//   node main.mjs

import { readFile } from 'node:fs/promises';
import { newQuickJSWASMModuleFromVariant } from 'quickjs-emscripten-core';
import variant from '@jitl/quickjs-singlefile-mjs-release-sync';
import { inThisEngine } from './bench.mjs';
import { inQuickJS } from './quickjs.mjs';

const { workloads } = JSON.parse(await readFile(new URL('./workloads.json', import.meta.url), 'utf8'));
const QuickJS = await newQuickJSWASMModuleFromVariant(variant);

let disagreed = 0;
for (const workload of workloads) {
  const quickjs = inQuickJS(QuickJS, workload.source, { runs: 1 });
  const v8 = inThisEngine(workload.source, 1);
  const same = JSON.stringify(quickjs.result) === JSON.stringify(v8.result);
  if (!same) disagreed++;
  console.log(`${workload.id}: ${JSON.stringify(quickjs.result)}${same ? '' : ` (V8: ${JSON.stringify(v8.result)})`}`);
}

// A program that never ends is stopped at its deadline.
try {
  inQuickJS(QuickJS, 'export function main() { while (true) {} }', { runs: 1, deadline: 200 });
  console.log('endless loop: not stopped');
  disagreed++;
} catch (error) {
  console.log(`endless loop: stopped (${error.message})`);
}
process.exitCode = disagreed ? 1 : 0;
