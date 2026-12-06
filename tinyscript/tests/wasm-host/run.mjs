#!/usr/bin/env node
// node tests/wasm-host/run.mjs RUNTIME.wasm MODULE.wasm: runs a --target wasm-host module's main on
// Node.js's WebAssembly engine against tinyscript-runtime.wasm, and prints its result as tinyscript
// run does. node tests/wasm-host/run.mjs MERGED.wasm runs a module tinyscript compile --link wrote.
import { readFileSync, writeSync } from 'node:fs';
import { Runtime, resultText } from './host.mjs';

const [runtimePath, modulePath] = process.argv.slice(2);
const runtime = await Runtime.load(readFileSync(runtimePath));
runtime.onOutput = (text) => writeSync(1, text);
try {
    if (modulePath) await runtime.open(readFileSync(modulePath));
    else await runtime.openMerged();
    if (runtime.program.main) {
        const text = resultText(runtime.call('main'));
        if (text) console.log(text);
    }
} catch (error) {
    console.error(`tinyscript: ${error.message}`);
    process.exit(1);
}
