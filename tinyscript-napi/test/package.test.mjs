// Full test suite for @tinyactors/tinyscript across all three subpath exports
// (".", "./node", "./wasm") plus cross-backend parity and worker-thread tests.
import { describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { Worker } from 'node:worker_threads';
import { fileURLToPath } from 'node:url';
import * as rootEntry from '@tinyactors/tinyscript';
import * as nodeEntry from '@tinyactors/tinyscript/node';
import * as wasmEntry from '@tinyactors/tinyscript/wasm';
import { registerSharedSuite } from './shared-suite.mjs';

registerSharedSuite({
  label: '@tinyactors/tinyscript',
  mod: rootEntry,
  expectedBackend: 'node',
  supportsSyncOpen: true,
});

registerSharedSuite({
  label: '@tinyactors/tinyscript/node',
  mod: nodeEntry,
  expectedBackend: 'node',
  supportsSyncOpen: true,
});

registerSharedSuite({
  label: '@tinyactors/tinyscript/wasm',
  mod: wasmEntry,
  expectedBackend: 'wasm',
  supportsSyncOpen: false,
});

describe('cross-backend parity (@tinyactors/tinyscript/node <-> @tinyactors/tinyscript/wasm)', () => {
  test('all three exports share identical export names and error/class constructors', () => {
    const keys = (obj) => Object.keys(obj).sort();
    assert.deepEqual(keys(rootEntry), keys(nodeEntry));
    assert.deepEqual(keys(rootEntry), keys(wasmEntry));
    assert.equal(rootEntry.Tinyscript, nodeEntry.Tinyscript);
    assert.equal(rootEntry.Tinyscript, wasmEntry.Tinyscript);
    assert.equal(rootEntry.TinyscriptError, wasmEntry.TinyscriptError);
    assert.equal(rootEntry.CBORError, wasmEntry.CBORError);
  });

  test('.tsb images compiled on native run identically on WASM and vice versa', async () => {
    const nativeTS = nodeEntry.open();
    const wasmTS = await wasmEntry.load();

    const source = `
      interface Order { id: string; cents: number[]; }
      export function summarize(order: Order) {
        const total = order.cents.reduce((a, b) => a + b, 0);
        return { id: order.id, total, count: order.cents.length };
      }
    `;

    const nativeBytes = nativeTS.compileToBytes(source, { filename: 'order.ts' });
    const wasmBytes = wasmTS.compileToBytes(source, { filename: 'order.ts' });
    assert.deepEqual(nativeBytes, wasmBytes, 'native and WASM compilers emit identical .tsb bytecode');

    // Run native-compiled .tsb on WASM runtime-only module.
    const wasmRT = await wasmEntry.loadRuntime();
    const wasmProg = wasmRT.loadImage(nativeBytes);
    const wasmEng = wasmRT.openEngine();
    const wasmSes = wasmEng.openSession(wasmProg);

    // Run WASM-compiled .tsb on native runtime-only handle.
    const nativeRT = nodeEntry.openRuntime();
    const nativeProg = nativeRT.loadImage(wasmBytes);
    const nativeEng = nativeRT.openEngine();
    const nativeSes = nativeEng.openSession(nativeProg);

    try {
      assert.equal(nativeProg.disassemble(), wasmProg.disassemble());

      const input = [{ id: 'ord-55', cents: [1200, 350, 450] }];
      nativeSes.call('summarize', input);
      wasmSes.call('summarize', input);

      const nStep = nativeSes.run(1_000_000);
      const wStep = wasmSes.run(1_000_000);
      assert.equal(nStep.status, 'done');
      assert.equal(wStep.status, 'done');
      assert.deepEqual(nativeSes.readResultCBOR(), wasmSes.readResultCBOR());
      assert.deepEqual(nativeSes.readResult(), wasmSes.readResult());
    } finally {
      nativeSes.close();
      nativeEng.close();
      nativeProg.close();
      wasmSes.close();
      wasmEng.close();
      wasmProg.close();
    }
  });

  test('native Node-API addon runs safely in a worker_threads Worker', async () => {
    const nodeEntryURL = new URL('../node.mjs', import.meta.url).href;
    const result = await new Promise((resolve, reject) => {
      const worker = new Worker(
        `
        import { parentPort } from 'node:worker_threads';
        import { open } from ${JSON.stringify(nodeEntryURL)};
        const ts = open();
        const program = ts.compile('export function fact(n: number): number { return n <= 1 ? 1 : n * fact(n - 1); }', { typescript: true });
        const engine = ts.openEngine();
        const session = engine.openSession(program);
        session.call('fact', [7]);
        session.run(100_000);
        const value = session.readResult();
        session.close();
        engine.close();
        program.close();
        parentPort.postMessage({ backend: ts.backend, value });
        `,
        { eval: true },
      );
      worker.on('message', resolve);
      worker.on('error', reject);
    });
    assert.deepEqual(result, { backend: 'node', value: 5040 });
  });

  test('explicit ./node rejects custom WASM source argument', async () => {
    await assert.rejects(() => nodeEntry.load(new Uint8Array([0, 97, 115, 109])), TypeError);
    await assert.rejects(() => nodeEntry.loadRuntime(new Uint8Array([0, 97, 115, 109])), TypeError);
  });

  test('default "." delegates load(source) to WebAssembly when given an explicit WASM URL', async () => {
    const wasmURL = new URL('../wasm/tinyscript.wasm', import.meta.url);
    const ts = await rootEntry.load(wasmURL);
    assert.equal(ts.backend, 'wasm');
    assert.equal(ts.hasCompiler, true);
  });

  test('native handles dropped without close() do not crash on worker teardown', async () => {
    const nodeEntryURL = new URL('../node.mjs', import.meta.url).href;
    const code = await new Promise((resolve, reject) => {
      const worker = new Worker(
        `
        import { open } from ${JSON.stringify(nodeEntryURL)};
        const ts = open();
        const program = ts.compile('export function f() { return 42; }');
        const engine = ts.openEngine();
        const session = engine.openSession(program);
        session.call('f');
        session.run(100_000);
        // Intentionally drop all three handles without close() to exercise finalizer ordering.
        `,
        { eval: true },
      );
      worker.on('error', reject);
      worker.on('exit', resolve);
    });
    assert.equal(code, 0, `worker exited cleanly (${fileURLToPath(import.meta.url)})`);
  });
});
