// The engines the playground runs a workload in, the same in a page and in
// Node.js (main.mjs). Each is made once (`make`, given what only its host
// can load: quickjs-wasi's module) and then runs a workload's main()
// `runs` times, each call timed, and stops a run that passes `deadline`
// milliseconds with the engine's own bound, so a program that never ends
// fails instead of hanging the page.
//
// quickjs-ng and quickjs-wasi are the default pair: what people run
// JavaScript sandboxes on today. djs and Psychoscript are the extra
// engines a reader can add. Duktape is not here: its only WebAssembly
// build on npm (duktape-wasm 0.2.0, 2022) returns no values.

import { newQuickJSWASMModuleFromVariant, shouldInterruptAfterDeadline } from 'quickjs-emscripten-core';
import ng from '@jitl/quickjs-ng-wasmfile-release-sync';
import { QuickJS as QuickJSWASI } from 'quickjs-wasi';
import { Sandbox } from '@earendil-works/djs';
import { Runtime } from 'psychoscript';
import { script } from './bench.mjs';

// The calls of main(), each timed, and the result they agree on.
async function timed(runs, call) {
  const times = [];
  let result;
  for (let run = 0; run < runs; run++) {
    const start = performance.now();
    const value = await call();
    times.push(performance.now() - start);
    if (run > 0 && value !== result) throw new Error(`run ${run + 1} returned ${value}, not ${result}`);
    result = value;
  }
  return { result, times };
}

const message = (error) => (typeof error === 'object' && error ? `${error.name}: ${error.message}` : String(error));

export const engines = [
  {
    id: 'quickjs-ng',
    name: 'quickjs-ng',
    about: 'quickjs-ng 0.12.1 compiled to WebAssembly with Emscripten (quickjs-emscripten)',
    async make() {
      const QuickJS = await newQuickJSWASMModuleFromVariant(ng);
      return {
        run(source, { runs, deadline, memory = 64 * 1024 * 1024 }) {
          const runtime = QuickJS.newRuntime();
          runtime.setMemoryLimit(memory);
          const vm = runtime.newContext();
          const value = (answer) => {
            if (answer.error) {
              const error = vm.dump(answer.error);
              answer.error.dispose();
              throw new Error(message(error));
            }
            const result = vm.dump(answer.value);
            answer.value.dispose();
            return result;
          };
          try {
            runtime.setInterruptHandler(shouldInterruptAfterDeadline(Date.now() + deadline));
            value(vm.evalCode(script(source), 'workload.js'));
            return timed(runs, () => {
              runtime.setInterruptHandler(shouldInterruptAfterDeadline(Date.now() + deadline));
              return value(vm.evalCode('main()', 'run.js'));
            }).finally(() => { vm.dispose(); runtime.dispose(); });
          } catch (error) {
            vm.dispose();
            runtime.dispose();
            throw error;
          }
        },
      };
    },
  },
  {
    id: 'quickjs-wasi',
    name: 'quickjs-wasi',
    about: 'quickjs-ng compiled to a WASI reactor with wasi-sdk, by Vercel Labs',
    async make({ wasi }) {
      return {
        async run(source, { runs, deadline }) {
          let until = Infinity;
          const vm = await QuickJSWASI.create({ wasm: wasi, memoryLimit: 64 * 1024 * 1024, interruptHandler: () => performance.now() > until });
          try {
            until = performance.now() + deadline;
            vm.evalCode(`'use strict';\n${script(source)}`, 'workload.js').dispose();
            const main = vm.global.getProp('main');
            return await timed(runs, () => {
              until = performance.now() + deadline;
              const handle = vm.callFunction(main, vm.undefined);
              const result = vm.dump(handle);
              handle.dispose();
              return result;
            });
          } finally {
            vm.dispose();
          }
        },
      };
    },
  },
  {
    id: 'djs',
    name: 'djs',
    about: 'A JavaScript engine in no_std Rust, compiled to WebAssembly, by earendil-works',
    extra: true,
    async make() {
      return {
        async run(source, { runs }) {
          // djs bounds a run by fuel, not time: about five seconds of this machine's work.
          const sandbox = await Sandbox.create({ maxFuel: 1_500_000_000, memoryLimit: 64 * 1024 * 1024 });
          try {
            sandbox.run(`${script(source)}\nglobalThis.main = main;`);
            return await timed(runs, () => sandbox.run('return main();'));
          } finally {
            sandbox.dispose();
          }
        },
      };
    },
  },
  {
    id: 'psychoscript',
    name: 'Psychoscript',
    about: 'A bytecode VM written in TypeScript, running on this JavaScript engine, by Anomaly',
    extra: true,
    async make() {
      return {
        async run(source, { runs, deadline }) {
          const runtime = Runtime.make({ limits: { timeoutMs: deadline } });
          const program = `${script(source)}\nreturn main();`;
          return timed(runs, async () => {
            const answer = await runtime.execute(program);
            if (!answer.ok) throw new Error(answer.error.message.split('\n')[0]);
            return answer.value;
          });
        },
      };
    },
  },
];
