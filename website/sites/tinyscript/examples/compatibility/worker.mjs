// Dedicated Web Worker runner for one JavaScript engine on the Compatibility page.
// Instantiated as: new Worker('/examples/compatibility/worker.mjs?engine=<id>', { type: 'module' })
// Each engine keeps its compiled WASM module warm inside its own worker thread,
// while the main thread enforces hard timeouts with worker.terminate().

import { assembleTest, classifyOutcome, parseErrorHeader, RUNS_DEFAULT, summarizeTimes } from './harness-util.mjs';

const engineID = new URL(import.meta.url).searchParams.get('engine') || 'tinyscript';
const encoder = new TextEncoder();
const decoder = new TextDecoder();

const TS_OK = 0;
const TS_INVALID = 1;
const TS_UNSUPPORTED = 2;
const TS_LIMIT = 3;
const TS_YIELD = 5;
const TS_EFFECT = 6;
const TS_DONE = 7;
const TS_THROWN = 9;
const TS_NOTIFY = 10;
const TS_MODE_SCRIPT = 1;
const TS_MODE_MODULE = 2;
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
    if (major === 5) { const n = readUint(info); const map = {}; for (let i = 0; i < n; i++) { const k = read(); map[k] = read(); } return map; }
    if (major === 6) { readUint(info); return read(); }
    if (major === 7) {
      if (info === 20) return false;
      if (info === 21) return true;
      if (info === 22) return null;
      if (info === 23) return undefined;
      if (info === 26) { const v = view.getFloat32(at); at += 4; return v; }
      if (info === 27) { const v = view.getFloat64(at); at += 8; return v; }
    }
    return undefined;
  }
  return read();
}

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
  pushUint(0, 1);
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

let cachedRunner = null;

async function fetchBytes(path) {
  const url = new URL(path, self.location.origin).href;
  const response = await fetch(url);
  if (!response.ok) throw new Error(`HTTP ${response.status} loading ${path}`);
  return new Uint8Array(await response.arrayBuffer());
}

async function getRunner() {
  if (cachedRunner) return cachedRunner;

  if (engineID === 'tinyscript') {
    const bytes = await fetchBytes('/examples/playground/tinyscript.wasm');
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

    cachedRunner = {
      separatesCompile: true,
      async executeOnce(test, fixtures, harness, timeoutMs) {
        const flags = test.fl || [];
        if (flags.includes('noStrict') || flags.includes('raw')) {
          return {
            ...classifyOutcome({
              test,
              refused: true,
              errorMessage: 'tinyscript compiles strict-mode code only (noStrict/raw excluded)',
            }),
            compileMs: 0,
            runMs: 0,
          };
        }
        const { code, isModule } = assembleTest(test, harness, { includePrintShim: true });
        const mode = isModule ? TS_MODE_MODULE : TS_MODE_SCRIPT;

        ex.tinyscript_clear_files();
        if (fixtures) {
          for (const [fname, fbody] of Object.entries(fixtures)) {
            const nameBytes = encoder.encode(fname);
            const bodyBytes = encoder.encode(fbody);
            writeAndCall(nameBytes, (p, l) => ex.tinyscript_add_file(p, l));
            writeAndCall(bodyBytes, (p, l) => ex.tinyscript_set_file_body(p, l));
          }
        }

        const encoded = encoder.encode(code);
        const compileOnce = () => {
          const tCompile0 = performance.now();
          const compiled = writeAndCall(encoded, (ptr, len) => ex.tinyscript_compile(ptr, len, mode));
          const compileMs = performance.now() - tCompile0;
          if (compiled !== TS_OK) {
            const text = readOutputText();
            const refused = compiled === TS_UNSUPPORTED;
            const timedOut = compiled === TS_LIMIT && /budget|timeout/i.test(text);
            const parsed = parseErrorHeader(text);
            return {
              ok: false,
              compileMs,
              outcome: classifyOutcome({
                test,
                phase: refused ? null : 'compile',
                errorName: parsed.name || 'SyntaxError',
                errorMessage: text || `compile status ${compiled}`,
                refused,
                timedOut,
              }),
            };
          }
          return { ok: true, compileMs };
        };

        const firstCompile = compileOnce();
        if (!firstCompile.ok) {
          return {
            ...firstCompile.outcome,
            compileMs: firstCompile.compileMs,
            runMs: firstCompile.compileMs,
            rerunPrepared: (firstCompile.outcome.verdict === 'pass' || firstCompile.outcome.verdict === 'fail')
              ? () => {
                const again = compileOnce();
                return { runMs: again.compileMs, outcome: again.outcome };
              }
              : null,
            cleanup: () => { ex.tinyscript_close(); ex.tinyscript_clear_files(); },
          };
        }
        const compileMs = firstCompile.compileMs;

        const runOne = () => {
          const stdout = [];
          const tRun0 = performance.now();
          const started = ex.tinyscript_start(mode);
          if (started !== TS_OK) {
            const text = readOutputText();
            return {
              runMs: performance.now() - tRun0,
              outcome: classifyOutcome({
                test,
                phase: 'runtime',
                errorName: 'Error',
                errorMessage: text || `start status ${started}`,
                stdout,
              }),
            };
          }
          const until = performance.now() + timeoutMs;
          for (;;) {
            const status = ex.tinyscript_step(TS_CHUNK_FUEL);
            if (status === TS_DONE) {
              return {
                runMs: performance.now() - tRun0,
                outcome: classifyOutcome({ test, phase: null, stdout }),
              };
            }
            if (status === TS_YIELD) {
              if (performance.now() > until) {
                return {
                  runMs: performance.now() - tRun0,
                  outcome: classifyOutcome({ test, timedOut: true, errorMessage: 'execution deadline exceeded', stdout }),
                };
              }
              continue;
            }
            if (status === TS_EFFECT || status === TS_NOTIFY) {
              const frame = decodeCBOR(readOutputBytes());
              const isNotification = status === TS_NOTIFY || (Array.isArray(frame) && frame.length === 3 && frame[0] === 4);
              const id = isNotification ? 0 : (Array.isArray(frame) ? frame[1] : 0);
              const method = isNotification ? (Array.isArray(frame) ? frame[1] : '') : (Array.isArray(frame) ? frame[2] : '');
              const args = isNotification ? (Array.isArray(frame) ? frame[2] : []) : (Array.isArray(frame) ? frame[3] : []);
              let replyValue = null;
              if (method === 'console.write') {
                const decodeArg = (arg) => (arg instanceof Uint8Array ? decoder.decode(arg) : String(arg ?? ''));
                const msg = Array.isArray(args) ? args.map(decodeArg).join(' ') : decodeArg(args);
                for (const line of msg.split(/\r?\n/)) {
                  if (line !== '') stdout.push(line);
                }
                replyValue = null;
              } else if (method === 'clock.now') {
                replyValue = Date.now();
              } else if (method === 'random.next') {
                replyValue = Math.random();
              } else {
                return {
                  runMs: performance.now() - tRun0,
                  outcome: classifyOutcome({ test, refused: true, errorMessage: `unsupported host effect: ${method}`, stdout }),
                };
              }
              if (!isNotification) {
                const reply = encodeHostReply(id, replyValue);
                const replied = writeAndCall(reply, (p, l) => ex.tinyscript_reply(p, l));
                if (replied !== TS_OK) {
                  return {
                    runMs: performance.now() - tRun0,
                    outcome: classifyOutcome({ test, phase: 'runtime', errorMessage: `host reply failed (${replied})`, stdout }),
                  };
                }
              }
              continue;
            }
            const text = readOutputText();
            const refused = status === TS_UNSUPPORTED;
            const parsed = parseErrorHeader(text);
            return {
              runMs: performance.now() - tRun0,
              outcome: classifyOutcome({
                test,
                phase: refused ? null : (status === TS_THROWN ? 'runtime' : 'runtime'),
                errorName: parsed.name || (status === TS_THROWN ? 'Error' : ''),
                errorMessage: parsed.message || text || `status ${status}`,
                refused,
                stdout,
              }),
            };
          }
        };

        try {
          const first = runOne();
          return {
            ...first.outcome,
            compileMs,
            runMs: first.runMs,
            rerunPrepared: runOne,
            cleanup: () => { ex.tinyscript_close(); ex.tinyscript_clear_files(); },
          };
        } catch (err) {
          ex.tinyscript_close();
          ex.tinyscript_clear_files();
          throw err;
        }
      },
    };
    return cachedRunner;
  }

  if (engineID === 'quickjs-wasi') {
    const [{ QuickJS: QuickJSWASI, EvalFlags }, bytes] = await Promise.all([
      import(new URL('/vendor/quickjs-wasi/dist/index.js', self.location.origin).href),
      fetchBytes('/vendor/quickjs-wasi/quickjs.wasm'),
    ]);
    const wasmModule = await WebAssembly.compile(bytes);

    cachedRunner = {
      separatesCompile: true,
      async executeOnce(test, fixtures, harness, timeoutMs) {
        const { code, isModule, isNoStrict, isRaw } = assembleTest(test, harness, { includePrintShim: false });
        const evalFlags = (isModule ? EvalFlags.TYPE_MODULE : EvalFlags.TYPE_GLOBAL)
          | (!isModule && !isRaw && !isNoStrict ? EvalFlags.STRICT : 0);

        const runFresh = async (precompiledBytecode) => {
          const stdout = [];
          let until = performance.now() + timeoutMs;
          const moduleLoader = fixtures ? {
            normalize(_base, name) {
              return String(name).replace(/^\.\//, '');
            },
            load(name) {
              const key = String(name).replace(/^\.\//, '');
              if (Object.prototype.hasOwnProperty.call(fixtures, key)) return fixtures[key];
              throw new Error(`module not found: ${name}`);
            },
          } : undefined;

          const vm = await QuickJSWASI.create({
            wasm: wasmModule,
            memoryLimit: 64 * 1024 * 1024,
            interruptHandler: () => performance.now() > until,
            moduleLoader,
          });
          try {
            const printFn = vm.newFunction('print', (...args) => {
              const line = args.map((arg) => {
                try { return String(vm.dump(arg)); } catch { return ''; }
              }).join(' ');
              stdout.push(line);
            });
            vm.global.setProp('print', printFn);
            printFn.dispose();

            let bytecode = precompiledBytecode;
            let compileMs = 0;
            if (!bytecode) {
              const tC0 = performance.now();
              try {
                bytecode = vm.compile(code, 'test.js', evalFlags);
              } catch (err) {
                compileMs = performance.now() - tC0;
                const parsed = parseErrorHeader(err?.message || String(err));
                const isTimeout = /interrupted/i.test(String(err?.message || err));
                return {
                  compileMs,
                  runMs: 0,
                  bytecode: null,
                  outcome: classifyOutcome({
                    test,
                    phase: isTimeout ? null : 'compile',
                    errorName: err?.name || parsed.name || 'SyntaxError',
                    errorMessage: parsed.message || err?.message || String(err),
                    timedOut: isTimeout,
                    stdout,
                  }),
                };
              }
              compileMs = performance.now() - tC0;
            }

            until = performance.now() + timeoutMs;
            const tR0 = performance.now();
            try {
              const handle = vm.evalBytecode(bytecode);
              try {
                vm.executePendingJobs();
                if (isModule) {
                  const settled = await vm.resolvePromise(handle);
                  if (settled && 'error' in settled) {
                    const errVal = vm.dump(settled.error);
                    settled.error.dispose();
                    const msg = typeof errVal === 'object' && errVal ? `${errVal.name || 'Error'}: ${errVal.message || ''}` : String(errVal);
                    const parsed = parseErrorHeader(msg);
                    return {
                      compileMs,
                      runMs: performance.now() - tR0,
                      bytecode,
                      outcome: classifyOutcome({
                        test,
                        phase: 'runtime',
                        errorName: errVal?.name || parsed.name || 'Error',
                        errorMessage: errVal?.message || parsed.message || msg,
                        stdout,
                      }),
                    };
                  }
                  if (settled && 'value' in settled) settled.value.dispose();
                }
              } finally {
                handle.dispose();
              }
              return {
                compileMs,
                runMs: performance.now() - tR0,
                bytecode,
                outcome: classifyOutcome({ test, phase: null, stdout }),
              };
            } catch (err) {
              const runMs = performance.now() - tR0;
              const rawMsg = err?.message || String(err);
              const isTimeout = /interrupted/i.test(rawMsg);
              const parsed = parseErrorHeader(rawMsg);
              return {
                compileMs,
                runMs,
                bytecode,
                outcome: classifyOutcome({
                  test,
                  phase: isTimeout ? null : 'runtime',
                  errorName: (err?.name && err.name !== 'Error' ? err.name : parsed.name) || 'Error',
                  errorMessage: parsed.message || rawMsg,
                  timedOut: isTimeout,
                  stdout,
                }),
              };
            }
          } finally {
            vm.dispose();
          }
        };

        const first = await runFresh(null);
        return {
          ...first.outcome,
          compileMs: first.compileMs,
          runMs: first.bytecode ? first.runMs : first.compileMs,
          rerunPrepared: first.bytecode
            ? async () => {
              const next = await runFresh(first.bytecode);
              return { runMs: next.runMs, outcome: next.outcome };
            }
            : ((first.outcome.verdict === 'pass' || first.outcome.verdict === 'fail')
              ? async () => {
                const next = await runFresh(null);
                return { runMs: next.compileMs, outcome: next.outcome };
              }
              : null),
        };
      },
    };
    return cachedRunner;
  }

  if (engineID === 'djs') {
    const [{ Sandbox }, bytes] = await Promise.all([
      import(new URL('/vendor/djs/dist/core.js', self.location.origin).href),
      fetchBytes('/vendor/djs/wasm/djs.wasm'),
    ]);
    const wasmModule = await WebAssembly.compile(bytes);

    cachedRunner = {
      separatesCompile: false,
      async executeOnce(test, _fixtures, harness, timeoutMs) {
        const flags = test.fl || [];
        if (flags.includes('module')) {
          return {
            ...classifyOutcome({
              test,
              refused: true,
              errorMessage: 'djs Sandbox executes codemode scripts, not raw ES modules',
            }),
            compileMs: null,
            runMs: 0,
          };
        }
        const { code } = assembleTest(test, harness, { includePrintShim: false });

        const runOne = () => {
          const stdout = [];
          let until = performance.now() + timeoutMs;
          const sandbox = new Sandbox({
            module: wasmModule,
            maxFuel: 250_000_000,
            memoryLimit: 64 * 1024 * 1024,
            interrupt: () => performance.now() > until,
            functions: {
              print(msg) {
                stdout.push(String(msg ?? ''));
              },
            },
            unhandledRejections: 'ignore',
          });
          const t0 = performance.now();
          try {
            sandbox.run('(0, eval)(__code);', { __code: code }, { filename: 'test.js' });
            return {
              runMs: performance.now() - t0,
              outcome: classifyOutcome({ test, phase: null, stdout }),
            };
          } catch (err) {
            const runMs = performance.now() - t0;
            const kind = err?.kind || '';
            const rawMsg = err?.message || String(err);
            const parsed = parseErrorHeader(rawMsg);
            const isTimeout = kind === 'fuel' || kind === 'aborted' || /out of fuel|aborted/i.test(rawMsg);
            const isSyntax = kind === 'syntax' || parsed.name === 'SyntaxError';
            // Note: indirect eval throws a runtime SyntaxError for parse errors inside the evaluated script.
            const phase = isTimeout ? null : (isSyntax && test.n && ['parse', 'early', 'resolution'].includes(test.n.phase) ? 'compile' : (kind === 'syntax' ? 'compile' : 'runtime'));
            return {
              runMs,
              outcome: classifyOutcome({
                test,
                phase,
                errorName: parsed.name || (kind === 'syntax' ? 'SyntaxError' : 'Error'),
                errorMessage: parsed.message || rawMsg,
                timedOut: isTimeout,
                stdout,
              }),
            };
          } finally {
            sandbox.dispose();
          }
        };

        const first = runOne();
        return {
          ...first.outcome,
          compileMs: null,
          runMs: first.runMs,
          rerunPrepared: runOne,
        };
      },
    };
    return cachedRunner;
  }

  if (engineID === 'psychoscript') {
    const { Host, Runtime } = await import(new URL('/vendor/psychoscript/dist/index.js', self.location.origin).href);

    cachedRunner = {
      separatesCompile: true,
      async executeOnce(test, _fixtures, harness, timeoutMs) {
        const flags = test.fl || [];
        if (flags.includes('module')) {
          return {
            ...classifyOutcome({
              test,
              refused: true,
              errorMessage: 'Psychoscript executes confined script programs, not ES modules',
            }),
            compileMs: 0,
            runMs: 0,
          };
        }
        const { code } = assembleTest(test, harness, { includePrintShim: false });
        const stdout = [];
        const makeRuntime = () => Runtime.make({
          limits: { timeoutMs },
          globals: () => ({
            print: Host.fn((args) => {
              stdout.push(args.map((arg) => String(arg ?? '')).join(' '));
              return undefined;
            }, { type: 'sync' }),
          }),
        });
        const runtime = makeRuntime();

        const compileOnce = () => {
          const tC0 = performance.now();
          const compiled = runtime.compile(code);
          const compileMs = performance.now() - tC0;
          if (!compiled.ok) {
            const kind = compiled.error?.kind || '';
            const msg = (compiled.error?.message || '').split('\n')[0];
            const refused = kind === 'UnsupportedSyntax' || /unsupported/i.test(kind);
            const parsed = parseErrorHeader(msg);
            return {
              ok: false,
              compileMs,
              outcome: classifyOutcome({
                test,
                phase: refused ? null : 'compile',
                errorName: parsed.name || (kind === 'ParseError' ? 'SyntaxError' : kind),
                errorMessage: msg || kind,
                refused,
              }),
            };
          }
          return { ok: true, compileMs, value: compiled.value };
        };

        const firstCompile = compileOnce();
        if (!firstCompile.ok) {
          return {
            ...firstCompile.outcome,
            compileMs: firstCompile.compileMs,
            runMs: firstCompile.compileMs,
            rerunPrepared: (firstCompile.outcome.verdict === 'pass' || firstCompile.outcome.verdict === 'fail')
              ? () => {
                const again = compileOnce();
                return { runMs: again.compileMs, outcome: again.outcome };
              }
              : null,
          };
        }
        const compileMs = firstCompile.compileMs;
        const script = firstCompile.value;
        const runOne = async () => {
          stdout.length = 0;
          const tR0 = performance.now();
          const answer = await runtime.execute(script);
          const runMs = performance.now() - tR0;
          if (!answer.ok) {
            const kind = answer.error?.kind || '';
            const msg = (answer.error?.message || '').split('\n')[0];
            const isTimeout = kind === 'TimeoutExceeded';
            const refused = kind === 'UnsupportedSyntax';
            const parsed = parseErrorHeader(msg);
            return {
              runMs,
              outcome: classifyOutcome({
                test,
                phase: (isTimeout || refused) ? null : 'runtime',
                errorName: parsed.name || kind || 'Error',
                errorMessage: parsed.message || msg,
                refused,
                timedOut: isTimeout,
                stdout: [...stdout],
              }),
            };
          }
          return {
            runMs,
            outcome: classifyOutcome({ test, phase: null, stdout: [...stdout] }),
          };
        };

        const first = await runOne();
        return {
          ...first.outcome,
          compileMs,
          runMs: first.runMs,
          rerunPrepared: runOne,
        };
      },
    };
    return cachedRunner;
  }

  throw new Error(`Unknown engine: ${engineID}`);
}

self.addEventListener('message', async (event) => {
  const msg = event.data;
  if (!msg || !msg.type) return;

  if (msg.type === 'run-test') {
    const { reqID, test, fixtures, harness, runs = RUNS_DEFAULT, timeoutMs = 4000 } = msg;
    try {
      const runner = await getRunner();
      // Warm-up run
      const warm = await runner.executeOnce(test, fixtures, harness, timeoutMs);
      if (warm.verdict === 'refused' || warm.verdict === 'timeout' || !warm.rerunPrepared) {
        if (warm.cleanup) warm.cleanup();
        self.postMessage({
          type: 'done',
          reqID,
          engine: engineID,
          verdict: warm.verdict,
          detail: warm.detail,
          separatesCompile: runner.separatesCompile,
          compileMs: warm.compileMs,
          stats: summarizeTimes(warm.runMs > 0 ? [warm.runMs] : []),
          completed: warm.verdict === 'pass' || warm.verdict === 'fail' ? 1 : 0,
          total: runs,
        });
        return;
      }

      const samples = [];
      let verdict = warm.verdict;
      let detail = warm.detail;
      try {
        for (let i = 0; i < runs; i++) {
          const step = await warm.rerunPrepared();
          samples.push(step.runMs);
          verdict = step.outcome.verdict;
          detail = step.outcome.detail;
          self.postMessage({
            type: 'progress',
            reqID,
            engine: engineID,
            completed: i + 1,
            total: runs,
            verdict,
            detail,
            separatesCompile: runner.separatesCompile,
            compileMs: warm.compileMs,
            stats: summarizeTimes(samples),
          });
          if (verdict === 'timeout' || verdict === 'refused') break;
        }
      } finally {
        if (warm.cleanup) warm.cleanup();
      }

      self.postMessage({
        type: 'done',
        reqID,
        engine: engineID,
        verdict,
        detail,
        separatesCompile: runner.separatesCompile,
        compileMs: warm.compileMs,
        stats: summarizeTimes(samples),
        completed: samples.length,
        total: runs,
      });
    } catch (err) {
      self.postMessage({
        type: 'done',
        reqID,
        engine: engineID,
        verdict: 'fail',
        detail: err?.message || String(err),
        separatesCompile: engineID !== 'djs',
        compileMs: null,
        stats: summarizeTimes([]),
        completed: 0,
        total: runs,
      });
    }
    return;
  }

  if (msg.type === 'run-one') {
    const { reqID, test, fixtures, harness, timeoutMs = 2500 } = msg;
    try {
      const runner = await getRunner();
      const res = await runner.executeOnce(test, fixtures, harness, timeoutMs);
      if (res.cleanup) res.cleanup();
      self.postMessage({
        type: 'one-done',
        reqID,
        engine: engineID,
        path: test.p,
        verdict: res.verdict,
        detail: res.detail,
        compileMs: res.compileMs,
        runMs: res.runMs,
      });
    } catch (err) {
      self.postMessage({
        type: 'one-done',
        reqID,
        engine: engineID,
        path: test.p,
        verdict: 'fail',
        detail: err?.message || String(err),
        compileMs: null,
        runMs: 0,
      });
    }
  }
});
