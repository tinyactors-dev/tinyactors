// The execution profiles (bench/profiles/README.md) on quickjs-wasi, as bench/profiles.c runs
// them on Tinyscript and QuickJS-ng: one VM, a WebAssembly instance of its own, per session.
// The WebAssembly module is compiled once, before the measurements, as a host that runs it
// keeps it; each run of a profile includes making its VMs and evaluating the program.
// quickjs-wasi evaluates scripts, not modules: the program's exports become declarations of
// a strict script. Prints the result and the median wall time in milliseconds, one a line, or
// {"error"} on one line.
//
//   node profiles.mjs PROGRAM EVENTS once|repeated|sessions

import { readFile } from 'node:fs/promises';
import { QuickJS } from 'quickjs-wasi';

const SESSIONS = 100;
const CALLS = 50;
const MEASUREMENTS = 5;

const [program, eventsFile, profile] = process.argv.slice(2);
const source = `'use strict';\n${(await readFile(program, 'utf8')).replace(/^export\s+/gm, '')}`;
const events = (await readFile(eventsFile, 'utf8')).split('\n').filter(Boolean).map((line) => {
  const tab = line.indexOf('\t');
  return { session: Number(line.slice(0, tab)), text: line.slice(tab + 1) };
});
const wasm = await WebAssembly.compile(await readFile(new URL(import.meta.resolve('quickjs-wasi/quickjs.wasm'))));

async function open() {
  const vm = await QuickJS.create({ wasm, memoryLimit: 64 * 1024 * 1024 });
  vm.evalCode(source, program).dispose();
  return vm;
}

// A call of a global function, then the promise jobs it left; its result, a Number.
function call(vm, name, argument) {
  const fn = vm.global.getProp(name);
  const args = argument === undefined ? [] : [typeof argument === 'string' ? vm.newString(argument) : vm.newNumber(argument)];
  const handle = vm.callFunction(fn, vm.undefined, ...args);
  const result = vm.dump(handle);
  handle.dispose();
  for (const arg of args) arg.dispose();
  fn.dispose();
  vm.executePendingJobs();
  return result;
}

async function run() {
  let sum = 0;
  if (profile === 'once' || profile === 'repeated') {
    const vm = await open();
    for (let seed = 1; seed <= (profile === 'once' ? 1 : CALLS); seed++) {
      call(vm, 'main', seed);
      sum += call(vm, 'summary');
    }
    vm.dispose();
  } else if (profile === 'sessions') {
    const vms = [];
    for (let i = 0; i < SESSIONS; i++) vms.push(await open());
    for (const event of events) call(vms[event.session], 'deliver', event.text);
    for (const vm of vms) {
      sum += call(vm, 'summary');
      vm.dispose();
    }
  } else throw new Error('the profile is once, repeated or sessions');
  return sum;
}

try {
  const times = [];
  let result;
  for (let i = 0; i < MEASUREMENTS; i++) {
    const start = process.hrtime.bigint();
    const sum = await run();
    times.push(Number(process.hrtime.bigint() - start) / 1e6);
    if (i > 0 && sum !== result) throw new Error(`the result ${sum} differs from ${result}`);
    result = sum;
  }
  times.sort((a, b) => a - b);
  console.log(`${result}\n${times[MEASUREMENTS >> 1].toFixed(3)}`);
} catch (error) {
  console.log(JSON.stringify({ error: `${error.name}: ${error.message}` }));
}
