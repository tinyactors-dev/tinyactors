#!/usr/bin/env node
// One workload's main() compiled with --target wasm-host and run on Node.js's WebAssembly engine against
// tinyscript-runtime.wasm, measured as bench/quickjs-wasi/run.mjs measures quickjs-wasi: one call for
// the result, then `measurements` warm calls, each timed, and their median. Prints {"result",
// "milliseconds"} as JSON, or {"error"}.
//
//   node bench.mjs build/tinyscript-runtime.wasm image.wasm 11
//   node bench.mjs --merged merged.wasm 11      (a module tinyscript compile --link wrote)
import { readFileSync } from 'node:fs';
import { Runtime, resultText } from './host.mjs';

const merged = process.argv[2] === '--merged';
const [runtimePath, imagePath, count = '11'] = merged ? [process.argv[3], null, process.argv[4]] : process.argv.slice(2);
const measurements = Number(count);
try {
    const runtime = await Runtime.load(readFileSync(runtimePath));
    if (merged) await runtime.openMerged();
    else await runtime.open(readFileSync(imagePath));
    const result = resultText(runtime.call('main'));
    const times = [];
    for (let i = 0; i < measurements; i++) {
        const start = process.hrtime.bigint();
        const again = resultText(runtime.call('main'));
        times.push(Number(process.hrtime.bigint() - start) / 1e6);
        if (again !== result) throw new Error(`result ${again} differs from ${result}`);
    }
    times.sort((a, b) => a - b);
    console.log(JSON.stringify({ result: JSON.parse(result), milliseconds: times[times.length >> 1] }));
} catch (error) {
    console.log(JSON.stringify({ error: `${error.name}: ${error.message}` }));
}
