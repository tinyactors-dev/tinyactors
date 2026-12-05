// A workload's main() in QuickJS, compiled to WebAssembly
// (quickjs-emscripten): `runs` calls, each timed from outside, each
// stopped after `deadline` milliseconds and refused past `memory` bytes, so
// a program that never ends or grows without bound fails instead of
// hanging the page.

import { shouldInterruptAfterDeadline } from 'quickjs-emscripten-core';
import { script } from './bench.mjs';

export function inQuickJS(QuickJS, source, { runs = 5, deadline = 5000, memory = 64 * 1024 * 1024 } = {}) {
  const runtime = QuickJS.newRuntime();
  runtime.setMemoryLimit(memory);
  const vm = runtime.newContext();
  const value = (answer) => {
    if (answer.error) {
      const error = vm.dump(answer.error);
      answer.error.dispose();
      throw new Error(typeof error === 'object' && error ? `${error.name}: ${error.message}` : String(error));
    }
    const result = vm.dump(answer.value);
    answer.value.dispose();
    return result;
  };
  try {
    runtime.setInterruptHandler(shouldInterruptAfterDeadline(Date.now() + deadline));
    value(vm.evalCode(script(source), 'workload.js'));
    const times = [];
    let result;
    for (let run = 0; run < runs; run++) {
      runtime.setInterruptHandler(shouldInterruptAfterDeadline(Date.now() + deadline));
      const start = performance.now();
      const answer = vm.evalCode('main()', 'run.js');
      times.push(performance.now() - start);
      result = value(answer);
    }
    return { result, times };
  } finally {
    vm.dispose();
    runtime.dispose();
  }
}
