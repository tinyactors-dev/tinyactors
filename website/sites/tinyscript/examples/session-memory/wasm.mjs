import { readFile } from 'node:fs/promises';
import { gzipSync } from 'node:zlib';
import { createRequire } from 'node:module';

const require = createRequire(new URL('../playground/package.json', import.meta.url));
const { QuickJS } = await import(require.resolve('quickjs-wasi'));
const { Sandbox: DjsSandbox } = await import(require.resolve('@earendil-works/djs'));

const SCENARIOS = [
  { name: 'idle-100', sessions: 100, records: 0 },
  { name: '5mb-100', sessions: 100, records: 340 },
  { name: '5mb-10', sessions: 10, records: 3400 },
];

const workloadPath = process.argv[2];
if (!workloadPath) {
  console.error('usage: node wasm.mjs WORKLOAD_JS');
  process.exit(2);
}

const rawSource = await readFile(workloadPath, 'utf8');
const scriptSource = `'use strict';\n${rawSource.replace(/^export\s+/gm, '')}`;

function callNumber(vm, name, args = []) {
  const fn = vm.global.getProp(name);
  const handles = args.map((v) => vm.newNumber(v));
  const res = vm.callFunction(fn, vm.undefined, ...handles);
  const value = vm.dump(res);
  res.dispose();
  for (const h of handles) h.dispose();
  fn.dispose();
  return value;
}

async function measureQuickJSWASI(scenario) {
  const wasmBytes = await readFile(require.resolve('quickjs-wasi/quickjs.wasm'));
  const wasm = await WebAssembly.compile(wasmBytes);
  const vms = [];
  let checksum = 0;
  let logicalBytes = 0;
  let linearBytes = 0;
  let mallocBytes = 0;
  let offloadRawBytes = 0;
  let offloadGzBytes = 0;

  for (let i = 0; i < scenario.sessions; i++) {
    const vm = await QuickJS.create({ wasm, memoryLimit: 64 * 1024 * 1024 });
    vm.evalCode(scriptSource, 'workload.js').dispose();
    callNumber(vm, 'init', [scenario.records, i + 1]);
    callNumber(vm, 'mutate', [1]);
    checksum += callNumber(vm, 'mutate', [2]);
    logicalBytes += callNumber(vm, 'payloadBytes', []);
    vm.runGC();
    vms.push(vm);
  }

  for (const vm of vms) {
    linearBytes += vm._getMemory().buffer.byteLength;
    const usage = vm.getMemoryUsage();
    mallocBytes += usage.mallocSize;
    const snap = vm.snapshot();
    const snapBytes = snap instanceof Uint8Array ? snap : snap.memory;
    offloadRawBytes += snapBytes.byteLength;
    offloadGzBytes += gzipSync(snapBytes).byteLength;
  }

  for (const vm of vms) vm.dispose();

  console.log(JSON.stringify({
    engine: 'quickjs-wasi',
    scenario: scenario.name,
    sessions: scenario.sessions,
    records: scenario.records,
    checksum,
    logicalBytes,
    baseBytes: 0,
    sessionsLiveBytes: linearBytes,
    sessionsMallocBytes: mallocBytes,
    offloadRawBytes,
    offloadGzBytes,
  }));
}

async function measureDjs(scenario) {
  const mod = await DjsSandbox.defaultModule();
  const sandboxes = [];
  const runs = [];
  let checksum = 0;
  let logicalBytes = 0;
  let heapBytes = 0;
  let linearBytes = 0;
  let offloadRawBytes = 0;
  let offloadGzBytes = 0;

  // Pause inside an async host call so djs holds the mutated state live and can snapshot it
  const djsProgram = `${scriptSource}
init(${scenario.records}, __seed);
mutate(1);
const __check = mutate(2);
const __bytes = payloadBytes();
await __park(__check, __bytes);
`;

  for (let i = 0; i < scenario.sessions; i++) {
    let seenCheck = 0;
    let seenBytes = 0;
    const sb = new DjsSandbox({
      module: mod,
      memoryLimit: 64 * 1024 * 1024,
      values: { __seed: i + 1 },
      asyncFunctions: {
        __park: (c, b) => {
          seenCheck = c;
          seenBytes = b;
          return 0;
        },
      },
    });
    const run = sb.begin(djsProgram, { filename: 'workload.js' });
    await run.advance();
    if (run.calls.length !== 1) {
      throw new Error(`djs unexpected open calls: ${run.calls.length}`);
    }
    const call = run.calls[0];
    seenCheck = Number(call.args[0]);
    seenBytes = Number(call.args[1]);
    checksum += seenCheck;
    logicalBytes += seenBytes;
    sb.collect();
    sandboxes.push(sb);
    runs.push(run);
  }

  for (let i = 0; i < sandboxes.length; i++) {
    heapBytes += sandboxes[i].heapSize;
    linearBytes += sandboxes[i].heapView().buffer.byteLength;
    const snap = runs[i].snapshot();
    offloadRawBytes += snap.byteLength;
    offloadGzBytes += gzipSync(snap).byteLength;
  }

  for (const sb of sandboxes) sb.dispose();

  console.log(JSON.stringify({
    engine: 'djs',
    scenario: scenario.name,
    sessions: scenario.sessions,
    records: scenario.records,
    checksum,
    logicalBytes,
    baseBytes: 0,
    sessionsLiveBytes: linearBytes,
    sessionsHeapBytes: heapBytes,
    offloadRawBytes,
    offloadGzBytes,
  }));
}

for (const scenario of SCENARIOS) {
  await measureQuickJSWASI(scenario);
  await measureDjs(scenario);
}
