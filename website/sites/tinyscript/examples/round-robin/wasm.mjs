import { readFile } from 'node:fs/promises';
import { createRequire } from 'node:module';

const require = createRequire(new URL('../playground/package.json', import.meta.url));
const { QuickJS } = await import(require.resolve('quickjs-wasi'));
const { Sandbox: DjsSandbox } = await import(require.resolve('@earendil-works/djs'));

const workloadPath = process.argv[2];
if (!workloadPath) {
  console.error('usage: node wasm.mjs WORKLOAD_JS');
  process.exit(2);
}

const rawSource = await readFile(workloadPath, 'utf8');
const scriptSource = `'use strict';\n${rawSource.replace(/^export\s+/gm, '')}`;

const SESSIONS = 100;
const WARMUP_SWEEPS = 2;
const MEASURE_SWEEPS = 10;

async function measureQuickJSWASI() {
  const wasmBytes = await readFile(require.resolve('quickjs-wasi/quickjs.wasm'));
  const wasm = await WebAssembly.compile(wasmBytes);
  const vms = [];
  const tickFns = [];

  for (let i = 0; i < SESSIONS; i++) {
    const vm = await QuickJS.create({ wasm, memoryLimit: 64 * 1024 * 1024 });
    vm.evalCode(scriptSource, 'workload.js').dispose();
    const initFn = vm.global.getProp('init');
    const seedHandle = vm.newNumber(i + 1);
    const initRes = vm.callFunction(initFn, vm.undefined, seedHandle);
    initRes.dispose();
    seedHandle.dispose();
    initFn.dispose();
    const tickFn = vm.global.getProp('tick');
    vm.runGC();
    vms.push(vm);
    tickFns.push(tickFn);
  }

  for (let s = 0; s < WARMUP_SWEEPS; s++) {
    for (let i = 0; i < SESSIONS; i++) {
      const vm = vms[i];
      const arg = vm.newNumber(17 + ((s + i) % 29));
      const res = vm.callFunction(tickFns[i], vm.undefined, arg);
      res.dispose();
      arg.dispose();
    }
  }

  let checksum = 0;
  const t0 = process.hrtime.bigint();
  for (let s = 0; s < MEASURE_SWEEPS; s++) {
    for (let i = 0; i < SESSIONS; i++) {
      const vm = vms[i];
      const arg = vm.newNumber(17 + ((WARMUP_SWEEPS + s + i) % 29));
      const res = vm.callFunction(tickFns[i], vm.undefined, arg);
      checksum += Number(vm.dump(res));
      res.dispose();
      arg.dispose();
    }
  }
  const elapsedNs = Number(process.hrtime.bigint() - t0);

  let linearBytes = 0;
  for (let i = 0; i < SESSIONS; i++) {
    vms[i].runGC();
    linearBytes += vms[i]._getMemory().buffer.byteLength;
    tickFns[i].dispose();
    vms[i].dispose();
  }

  const events = SESSIONS * MEASURE_SWEEPS;
  console.log(JSON.stringify({
    engine: 'quickjs-wasi',
    scenario: 'rr-100',
    sessions: SESSIONS,
    sweeps: MEASURE_SWEEPS,
    events,
    checksum,
    baseBytes: 0,
    sessionsLiveBytes: linearBytes,
    elapsedNs,
    usPerEvent: Number(((elapsedNs / 1000) / events).toFixed(4)),
  }));
}

async function measureDjs() {
  const mod = await DjsSandbox.defaultModule();
  const sandboxes = [];
  const runs = [];

  const djsProgram = `${scriptSource}
let __res = init(__seed);
while (true) {
  const __amt = await __next(__res);
  __res = tick(__amt);
}
`;

  for (let i = 0; i < SESSIONS; i++) {
    const sb = new DjsSandbox({
      module: mod,
      memoryLimit: 64 * 1024 * 1024,
      values: { __seed: i + 1 },
      asyncFunctions: {
        __next: () => 0,
      },
    });
    const run = sb.begin(djsProgram, { filename: 'workload.js' });
    await run.advance();
    if (run.calls.length !== 1) {
      throw new Error(`djs init unexpected calls: ${run.calls.length}`);
    }
    sb.collect();
    sandboxes.push(sb);
    runs.push(run);
  }

  for (let s = 0; s < WARMUP_SWEEPS; s++) {
    for (let i = 0; i < SESSIONS; i++) {
      const run = runs[i];
      run.settle(run.calls[0].id, { ok: true, value: 17 + ((s + i) % 29) });
      await run.advance();
    }
  }

  let checksum = 0;
  const t0 = process.hrtime.bigint();
  for (let s = 0; s < MEASURE_SWEEPS; s++) {
    for (let i = 0; i < SESSIONS; i++) {
      const run = runs[i];
      run.settle(run.calls[0].id, { ok: true, value: 17 + ((WARMUP_SWEEPS + s + i) % 29) });
      await run.advance();
      checksum += Number(run.calls[0].args[0]);
    }
  }
  const elapsedNs = Number(process.hrtime.bigint() - t0);

  let linearBytes = 0;
  for (let i = 0; i < SESSIONS; i++) {
    sandboxes[i].collect();
    linearBytes += sandboxes[i].heapView().buffer.byteLength;
    sandboxes[i].dispose();
  }

  const events = SESSIONS * MEASURE_SWEEPS;
  console.log(JSON.stringify({
    engine: 'djs',
    scenario: 'rr-100',
    sessions: SESSIONS,
    sweeps: MEASURE_SWEEPS,
    events,
    checksum,
    baseBytes: 0,
    sessionsLiveBytes: linearBytes,
    elapsedNs,
    usPerEvent: Number(((elapsedNs / 1000) / events).toFixed(4)),
  }));
}

await measureQuickJSWASI();
await measureDjs();
