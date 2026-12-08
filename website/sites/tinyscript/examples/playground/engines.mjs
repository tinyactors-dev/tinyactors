// The engines the playground runs a workload in, the same in a page and in
// Node.js (main.mjs). Each is loaded lazily on demand (`make`, given the
// pre-fetched WebAssembly bytes its host loaded) so opening /playground/
// never downloads unused engines. Each then runs a workload's main()
// `runs` times, each call timed, and stops a run that passes `deadline`
// milliseconds with the engine's own bound, so a program that never ends
// fails instead of hanging the page.
//
// tinyscript, quickjs-ng and quickjs-wasi are the default set. djs and
// Psychoscript are the extra engines a reader can add. Duktape is not here:
// its only WebAssembly build on npm (duktape-wasm 0.2.0, 2022) returns no values.

import { script } from './bench.mjs';

const encoder = new TextEncoder();
const decoder = new TextDecoder();

const TS_OK = 0;
const TS_YIELD = 5;
const TS_EFFECT = 6;
const TS_DONE = 7;
const TS_NOTIFY = 10;
const TS_OUTPUT_CBOR = 1;
const TS_CHUNK_FUEL = 20_000_000;

function decodeCBOR(bytes) {
  let at = 0;
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  function readUint(info) {
    if (info < 24) return info;
    if (info === 24) return bytes[at++];
    if (info === 25) { const v = view.getUint16(at); at += 2; return v; }
    if (info === 26) { const v = view.getUint32(at); at += 4; return v; }
    if (info === 27) { const v = view.getBigUint64(at); at += 8; return Number(v); }
    throw new Error(`unsupported CBOR length ${info}`);
  }
  function read() {
    const byte = bytes[at++];
    const major = byte >> 5;
    const info = byte & 31;
    if (major === 0) return readUint(info);
    if (major === 1) return -1 - readUint(info);
    if (major === 2) { const n = readUint(info); const slice = bytes.slice(at, at + n); at += n; return slice; }
    if (major === 3) { const n = readUint(info); const text = decoder.decode(bytes.subarray(at, at + n)); at += n; return text; }
    if (major === 4) { const n = readUint(info); const list = []; for (let i = 0; i < n; i++) list.push(read()); return list; }
    if (major === 5) { const n = readUint(info); const map = {}; for (let i = 0; i < n; i++) { const key = read(); map[key] = read(); } return map; }
    if (major === 6) {
      const tag = readUint(info);
      const value = read();
      if (tag === 2 || tag === 3) {
        let magnitude = 0n;
        for (const octet of value) magnitude = (magnitude << 8n) | BigInt(octet);
        return tag === 2 ? magnitude : -1n - magnitude;
      }
      return value;
    }
    if (major === 7) {
      if (info === 20) return false;
      if (info === 21) return true;
      if (info === 22) return null;
      if (info === 23) return undefined;
      if (info === 25) {
        const half = view.getUint16(at); at += 2;
        const sign = (half >> 15) ? -1 : 1;
        const exp = (half >> 10) & 31;
        const frac = half & 1023;
        return exp === 0 ? sign * (2 ** -14) * (frac / 1024)
          : exp === 31 ? (frac ? NaN : sign * Infinity)
            : sign * (2 ** (exp - 15)) * (1 + frac / 1024);
      }
      if (info === 26) { const v = view.getFloat32(at); at += 4; return v; }
      if (info === 27) { const v = view.getFloat64(at); at += 8; return v; }
    }
    throw new Error(`unsupported CBOR value (major ${major}, info ${info})`);
  }
  return read();
}

// Encode a host protocol v2 reply frame [2, id, value] for clock.now, random.next.
function encodeHostReply(id, value) {
  const out = [];
  const pushUint = (major, n) => {
    const hi = major << 5;
    if (n < 24) out.push(hi | n);
    else if (n < 256) out.push(hi | 24, n);
    else if (n < 65536) out.push(hi | 25, (n >> 8) & 255, n & 255);
    else out.push(hi | 26, (n >>> 24) & 255, (n >>> 16) & 255, (n >>> 8) & 255, n & 255);
  };
  pushUint(4, 3);
  pushUint(0, 2);
  pushUint(0, id);
  if (value === null) {
    out.push(0xf6);
  } else {
    out.push(0xfb);
    const scratch = new ArrayBuffer(8);
    new DataView(scratch).setFloat64(0, value, false);
    out.push(...new Uint8Array(scratch));
  }
  return new Uint8Array(out);
}

// Keep module sources unchanged; if an edited program omits `export` on main(),
// export it so tinyscript's module entry finds main().
function moduleSource(source) {
  return /\bexport\b/.test(source) ? source : source.replace(/^(\s*)((?:async\s+)?function\s+main\b)/m, '$1export $2');
}

function sameResult(a, b) {
  if (a === b) return true;
  if (typeof a === 'bigint' || typeof b === 'bigint') return a === b;
  if (a && b && typeof a === 'object' && typeof b === 'object') return JSON.stringify(a) === JSON.stringify(b);
  return false;
}

// The calls of main(), each timed, and the result they agree on.
async function timed(runs, call) {
  const times = [];
  let result;
  for (let run = 0; run < runs; run++) {
    const start = performance.now();
    const value = await call();
    times.push(performance.now() - start);
    if (run > 0 && !sameResult(value, result)) throw new Error(`run ${run + 1} returned ${JSON.stringify(value)}, not ${JSON.stringify(result)}`);
    result = value;
  }
  return { result, times };
}

const message = (error) => (typeof error === 'object' && error ? `${error.name}: ${error.message}` : String(error));

export const engines = [
  {
    id: 'tinyscript',
    name: 'tinyscript',
    about: 'tinyscript compiled to WebAssembly (wasm32-freestanding), running in this page',
    async make({ tinyscript }) {
      const bytes = await tinyscript;
      const { instance } = await WebAssembly.instantiate(bytes);
      const ex = instance.exports;
      const readOutputBytes = () => new Uint8Array(ex.memory.buffer, ex.tinyscript_output_data(), ex.tinyscript_output_length());
      const readOutputText = () => decoder.decode(readOutputBytes());
      const writeAndCall = (payload, fn) => {
        const size = payload.length || 1;
        const ptr = ex.wasm_alloc(size, 8);
        if (!ptr) throw new Error('out of WebAssembly memory');
        try {
          if (payload.length) new Uint8Array(ex.memory.buffer, ptr, payload.length).set(payload);
          return fn(ptr, payload.length);
        } finally {
          ex.wasm_free(ptr, size, 8);
        }
      };
      return {
        async run(source, { runs, deadline }) {
          const encoded = encoder.encode(moduleSource(source));
          const compiled = writeAndCall(encoded, (ptr, len) => ex.tinyscript_compile(ptr, len, 0));
          if (compiled !== TS_OK) throw new Error(readOutputText() || `compilation failed (status ${compiled})`);
          try {
            return await timed(runs, () => {
              const started = ex.tinyscript_start(0);
              if (started !== TS_OK) throw new Error(readOutputText() || `call failed (status ${started})`);
              const until = performance.now() + deadline;
              for (;;) {
                const status = ex.tinyscript_step(TS_CHUNK_FUEL);
                if (status === TS_DONE) {
                  if (ex.tinyscript_output_kind() === TS_OUTPUT_CBOR) return decodeCBOR(readOutputBytes());
                  const note = readOutputText();
                  if (note) throw new Error(note);
                  return undefined;
                }
                if (status === TS_YIELD) {
                  if (performance.now() > until) throw new Error('interrupted: deadline exceeded');
                  continue;
                }
                if (status === TS_EFFECT || status === TS_NOTIFY) {
                  const frame = decodeCBOR(readOutputBytes());
                  const isNotification = status === TS_NOTIFY || (Array.isArray(frame) && frame.length === 3 && frame[0] === 4);
                  const id = isNotification ? 0 : (Array.isArray(frame) ? frame[1] : 0);
                  const method = isNotification ? (Array.isArray(frame) ? frame[1] : '') : (Array.isArray(frame) ? frame[2] : '');
                  let replyValue;
                  if (method === 'clock.now') replyValue = Date.now();
                  else if (method === 'random.next') replyValue = Math.random();
                  else if (method === 'console.write') replyValue = null;
                  else throw new Error(`unsupported host effect: ${method}`);
                  if (!isNotification) {
                    const reply = encodeHostReply(id, replyValue);
                    const replied = writeAndCall(reply, (ptr, len) => ex.tinyscript_reply(ptr, len));
                    if (replied !== TS_OK) throw new Error(`host reply failed (status ${replied})`);
                  }
                  continue;
                }
                throw new Error(readOutputText() || `runtime error (status ${status})`);
              }
            });
          } finally {
            ex.tinyscript_close();
          }
        },
        compileWASMHost(source, { debug = false } = {}) {
          const encoded = encoder.encode(moduleSource(source));
          const started = performance.now();
          const status = writeAndCall(encoded, (ptr, len) => ex.tinyscript_compile_wasm_host(ptr, len, debug ? 1 : 0));
          const elapsed = performance.now() - started;
          if (status !== TS_OK) throw new Error(readOutputText() || `compilation failed (status ${status})`);
          return { bytes: new Uint8Array(readOutputBytes()), ms: elapsed };
        },
      };
    },
  },
  {
    id: 'quickjs-ng',
    name: 'quickjs-ng',
    about: 'quickjs-ng 0.12.1 compiled to WebAssembly with Emscripten (quickjs-emscripten)',
    async make({ ngWASM } = {}) {
      const [{ newQuickJSWASMModuleFromVariant, newVariant, shouldInterruptAfterDeadline }, { default: ng }] = await Promise.all([
        import('quickjs-emscripten-core'),
        import('@jitl/quickjs-ng-wasmfile-release-sync'),
      ]);
      const variant = ngWASM ? newVariant(ng, { wasmBinary: await ngWASM }) : ng;
      const QuickJS = await newQuickJSWASMModuleFromVariant(variant);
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
            const handle = answer.value;
            try {
              const jobs = runtime.executePendingJobs();
              if (jobs.error) {
                const error = vm.dump(jobs.error);
                jobs.error.dispose();
                throw new Error(message(error));
              }
              const state = vm.getPromiseState(handle);
              if (state.type === 'pending') throw new Error('main() returned a pending Promise');
              if (state.type === 'rejected') {
                const error = vm.dump(state.error);
                state.error.dispose();
                throw new Error(message(error));
              }
              if (state.notAPromise) return vm.dump(handle);
              const result = vm.dump(state.value);
              state.value.dispose();
              return result;
            } finally {
              handle.dispose();
            }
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
      const [{ QuickJS: QuickJSWASI }, bytes] = await Promise.all([import('quickjs-wasi'), wasi]);
      const module = bytes instanceof WebAssembly.Module ? bytes : await WebAssembly.compile(bytes);
      return {
        async run(source, { runs, deadline }) {
          let until = Infinity;
          const vm = await QuickJSWASI.create({ wasm: module, memoryLimit: 64 * 1024 * 1024, interruptHandler: () => performance.now() > until });
          try {
            until = performance.now() + deadline;
            vm.evalCode(`'use strict';\n${script(source)}`, 'workload.js').dispose();
            const main = vm.global.getProp('main');
            return await timed(runs, async () => {
              until = performance.now() + deadline;
              const handle = vm.callFunction(main, vm.undefined);
              try {
                vm.executePendingJobs();
                const settled = await vm.resolvePromise(handle);
                if ('error' in settled) {
                  const error = vm.dump(settled.error);
                  settled.error.dispose();
                  throw new Error(message(error));
                }
                const result = vm.dump(settled.value);
                settled.value.dispose();
                return result;
              } finally {
                handle.dispose();
              }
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
    async make({ djsWASM } = {}) {
      const [{ Sandbox }, bytes] = await Promise.all([import('@earendil-works/djs/core'), djsWASM]);
      const module = await WebAssembly.compile(bytes);
      return {
        async run(source, { runs, deadline }) {
          let until = performance.now() + deadline;
          const sandbox = await Sandbox.create({
            module,
            maxFuel: 1_500_000_000,
            memoryLimit: 64 * 1024 * 1024,
            interrupt: () => performance.now() > until,
          });
          try {
            sandbox.run(`${script(source)}\nglobalThis.main = main;`);
            return await timed(runs, () => {
              until = performance.now() + deadline;
              return sandbox.run('return main();');
            });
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
      const { Runtime } = await import('psychoscript');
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
