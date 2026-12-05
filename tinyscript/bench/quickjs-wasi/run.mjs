// One workload's main() in quickjs-wasi (quickjs-ng compiled to WebAssembly,
// run by Node.js's WebAssembly engine), measured as bench/engines.c measures
// tinyscript and QuickJS-ng: one call for the result, then `measurements`
// warm calls, each timed, and their median. Prints {"result", "milliseconds"}
// as JSON, or {"error"}.
//
//   node run.mjs ../checksum.js 11

import { readFile } from 'node:fs/promises';
import { QuickJS } from 'quickjs-wasi';

const [file, count = '11'] = process.argv.slice(2);
const measurements = Number(count);
// quickjs-wasi evaluates scripts: the module's exports become declarations,
// and the script is strict, as a module is.
const source = `'use strict';\n${(await readFile(file, 'utf8')).replace(/^export\s+/gm, '')}`;
const wasm = await readFile(new URL(import.meta.resolve('quickjs-wasi/quickjs.wasm')));

try {
  const vm = await QuickJS.create({ wasm, memoryLimit: 512 * 1024 * 1024 });
  vm.evalCode(source, file).dispose();
  const main = vm.global.getProp('main');
  const call = () => {
    const value = vm.callFunction(main, vm.undefined);
    const result = vm.dump(value);
    value.dispose();
    return result;
  };
  const result = call();
  const times = [];
  for (let i = 0; i < measurements; i++) {
    const start = process.hrtime.bigint();
    const again = call();
    times.push(Number(process.hrtime.bigint() - start) / 1e6);
    if (again !== result) throw new Error(`result ${again} differs from ${result}`);
  }
  times.sort((a, b) => a - b);
  console.log(JSON.stringify({ result, milliseconds: times[times.length >> 1] }));
} catch (error) {
  console.log(JSON.stringify({ error: `${error.name}: ${error.message}` }));
}
