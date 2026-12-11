// Shared parity test suite run against all three exports of @tinyactors/tinyscript:
// ".", "./node" (native Node-API), and "./wasm" (zero-import WebAssembly).
//
// Covers all 15 tinyscript/spec/api.xml core scenarios, TypeScript erasure,
// multi-file compilation, classic scripts, WASM emit, fuel slicing, GC,
// host protocol v1 (sync, async, timers, TLA, hostHooks, timeZone),
// offload/reload/disk/scopeKey/tampered rejection, CBOR strictness, and lifecycle guards.
import { after, before, describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { api as specAPI } from '../../tinyscript/api/api.mjs';

function hexToBytes(hex) {
  const out = new Uint8Array(hex.length / 2);
  for (let i = 0; i < out.length; i += 1) {
    out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

function bytesToHex(bytes) {
  let out = '';
  for (let i = 0; i < bytes.length; i += 1) {
    out += bytes[i].toString(16).padStart(2, '0');
  }
  return out;
}

export function registerSharedSuite({ label, mod, expectedBackend, supportsSyncOpen }) {
  const {
    CBORError,
    FRAME_KIND,
    HOST_PROTOCOL_VERSION,
    TinyscriptError,
    decodeCBOR,
    decodeFrame,
    encodeCBOR,
    encodeReply,
    encodeThrownReply,
    load,
    loadRuntime,
    open,
    openRuntime,
  } = mod;

  describe(`[${label}] loading and version metadata`, () => {
    test('load() exposes backend, version, hostProtocolVersion, and compiler capability', async () => {
      const ts = await load();
      assert.equal(ts.backend, expectedBackend);
      assert.match(ts.version, /^\d+\.\d+\.\d+$/);
      assert.equal(ts.hostProtocolVersion, HOST_PROTOCOL_VERSION);
      assert.equal(ts.hostProtocolVersion, 1);
      assert.equal(ts.hasCompiler, true);
    });

    test('loadRuntime() opens a runtime-only instance without compiler', async () => {
      const rt = await loadRuntime();
      assert.equal(rt.backend, expectedBackend);
      assert.match(rt.version, /^\d+\.\d+\.\d+$/);
      assert.equal(rt.hostProtocolVersion, 1);
      assert.equal(rt.hasCompiler, false);
      assert.throws(
        () => rt.compile('export function main() { return 1; }'),
        (error) => error instanceof TinyscriptError && error.kind === 'unsupported',
      );
      assert.throws(
        () => rt.compileToWASM('export function main() { return 1; }'),
        (error) => error instanceof TinyscriptError && error.kind === 'unsupported',
      );
    });

    test('open() and openRuntime() match backend sync support', () => {
      if (supportsSyncOpen) {
        const ts = open();
        assert.equal(ts.backend, expectedBackend);
        assert.equal(ts.hasCompiler, true);
        const rt = openRuntime();
        assert.equal(rt.backend, expectedBackend);
        assert.equal(rt.hasCompiler, false);
      } else {
        assert.throws(
          () => open(),
          (error) => error instanceof TinyscriptError && error.kind === 'unsupported',
        );
        assert.throws(
          () => openRuntime(),
          (error) => error instanceof TinyscriptError && error.kind === 'unsupported',
        );
      }
    });
  });

  describe(`[${label}] spec/api.xml core scenarios`, () => {
    let ts;
    let engine;

    before(async () => {
      ts = await load();
      engine = ts.openEngine();
    });

    after(() => {
      if (engine && !engine.closed) engine.close();
    });

    for (const scenario of specAPI.scenarios) {
      test(`scenario: ${scenario.id} — ${scenario.summary}`, () => {
        const program = ts.compile(scenario.source, { filename: 'scenario.js' });
        const session = engine.openSession(program);
        let lastRequestID = 0;
        try {
          for (const step of scenario.steps) {
            if (step.step === 'call') {
              assert.equal(step.expect, 'OK');
              session.call(step.export);
            } else if (step.step === 'run') {
              const out = session.run(step.fuel);
              assert.equal(out.status, step.expect.toLowerCase());
              if (out.requestID) lastRequestID = out.requestID;
              if (step.message) {
                assert.ok(out.frameBytes, 'expected CBOR frame bytes');
                assert.equal(bytesToHex(out.frameBytes), step.message);
              }
              if (step.result) {
                assert.equal(bytesToHex(session.readResultCBOR()), step.result);
              }
              if (step.thrown) {
                const exception = session.readException();
                assert.equal(exception.name, step.thrown);
              }
            } else if (step.step === 'reply') {
              const frame = hexToBytes(step.frame);
              if (step.expect === 'OK') {
                session.replyFrame(frame);
              } else {
                assert.throws(
                  () => session.replyFrame(frame),
                  (error) => error instanceof TinyscriptError && error.status === step.expect.toLowerCase(),
                );
              }
            } else if (step.step === 'resume') {
              assert.equal(step.expect, 'OK');
              const value = step.value ? decodeCBOR(hexToBytes(step.value)) : undefined;
              session.resume(lastRequestID, { kind: step.kind.toLowerCase(), value });
            } else if (step.step === 'cancel') {
              assert.equal(step.expect, 'OK');
              session.cancel();
            } else {
              assert.fail(`unhandled scenario step: ${step.step}`);
            }
          }
        } finally {
          session.close();
          program.close();
        }
      });
    }
  });

  describe(`[${label}] TypeScript compilation, multi-file modules, scripts, and WASM emit`, () => {
    test('compiles and runs erasable TypeScript with interfaces, enums, generics, and multi-file imports', async () => {
      const ts = await load();
      const program = ts.compile(
        `
        import type { LineItem } from "./types.ts";
        import { applyDiscount } from "./pricing.ts";

        const enum Tier { Standard = 0, Preferred = 10 }

        interface Invoice {
          readonly id: string;
          items: readonly LineItem[];
        }

        class Calculator {
          constructor(public readonly taxRate: number) {}
          total(invoice: Invoice, preferred: boolean): number {
            let subtotal = 0;
            for (const item of invoice.items) {
              subtotal += item.cents * item.quantity;
            }
            const discount = preferred ? Tier.Preferred : Tier.Standard;
            return Math.round(applyDiscount(subtotal, discount) * (1 + this.taxRate));
          }
        }

        export function compute(invoice: Invoice, preferred: boolean): number {
          const calc = new Calculator(0.1);
          return calc.total(invoice, preferred);
        }
        `,
        {
          filename: 'invoice.ts',
          files: {
            'types.ts': 'export interface LineItem { sku: string; cents: number; quantity: number; }',
            'pricing.ts': 'export function applyDiscount(cents: number, pct: number): number { return cents * (100 - pct) / 100; }',
          },
        },
      );
      const engine = ts.openEngine();
      const session = engine.openSession(program);
      try {
        session.call('compute', [
          {
            id: 'inv-42',
            items: [
              { sku: 'book', cents: 2000, quantity: 2 },
              { sku: 'pen', cents: 500, quantity: 2 },
            ],
          },
          true,
        ]);
        const step = session.run(1_000_000);
        assert.equal(step.status, 'done');
        assert.equal(session.readResult(), 4950);
      } finally {
        session.close();
        engine.close();
        program.close();
      }
    });

    test('supports typescript: true shorthand, classic script mode, and disassembly', async () => {
      const ts = await load();
      const typed = ts.compile('export function double(n: number): number { return n * 2; }', { typescript: true });
      assert.ok(typed.image.length > 0);
      const listing = typed.disassemble();
      assert.ok(listing.length > 0);

      const scriptProg = ts.compile('const orderTotal = 19 + 23; globalThis.answer = orderTotal;', { script: true });
      const engine = ts.openEngine();
      const s1 = engine.openSession(typed);
      const s2 = engine.openSession(scriptProg);
      try {
        s1.call('double', [21]);
        assert.equal(s1.run(100_000).status, 'done');
        assert.equal(s1.readResult(), 42);

        s2.call('main');
        assert.equal(s2.run(100_000).status, 'done');
      } finally {
        s2.close();
        s1.close();
        engine.close();
        scriptProg.close();
        typed.close();
      }
    });

    test('reports structured compile diagnostics on syntax errors', async () => {
      const ts = await load();
      assert.throws(
        () => ts.compile('export function broken( { return 1; }', { filename: 'broken.js' }),
        (error) => {
          assert.ok(error instanceof TinyscriptError);
          assert.equal(error.kind, 'compile');
          assert.equal(error.source, 'broken.js');
          assert.ok(error.reason.length > 0);
          return true;
        },
      );
    });

    test('compileToWASM emits a valid WebAssembly binary header', async () => {
      const ts = await load();
      const wasm = ts.compileToWASM('export function add(a: number, b: number): number { return a + b; }', {
        typescript: true,
      });
      assert.ok(wasm instanceof Uint8Array);
      assert.ok(wasm.length > 8);
      assert.deepEqual(Array.from(wasm.slice(0, 8)), [0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00]);
    });

    test('compileToBytes image loads and runs on loadRuntime()', async () => {
      const compiler = await load();
      const runtime = await loadRuntime();
      const image = compiler.compileToBytes(
        'export function score(values: number[]): number { return values.reduce((a, b) => a + b, 0); }',
        { typescript: true },
      );
      const program = runtime.loadImage(image);
      const engine = runtime.openEngine();
      const session = engine.openSession(program);
      try {
        session.call('score', [[10, 20, 12]]);
        assert.equal(session.run(100_000).status, 'done');
        assert.equal(session.readResult(), 42);
      } finally {
        session.close();
        engine.close();
        program.close();
      }
    });
  });

  describe(`[${label}] isolated realms, fuel slicing, and garbage collection`, () => {
    test('two sessions on one engine stay isolated and interleave fuel slices', async () => {
      const ts = await load();
      const program = ts.compile(`
        let count = 0;
        export function bump(steps) {
          for (let i = 0; i < steps; i++) count += 1;
          return count;
        }
        export function current() { return count; }
      `);
      const engine = ts.openEngine();
      const alice = engine.openSession(program);
      const bob = engine.openSession(program);
      try {
        alice.call('bump', [400]);
        bob.call('bump', [200]);

        let aliceDone = false;
        let bobDone = false;
        let slices = 0;
        while (!aliceDone || !bobDone) {
          if (!aliceDone) {
            const step = alice.run(40);
            if (step.status === 'done') aliceDone = true;
            else assert.equal(step.status, 'yield');
          }
          if (!bobDone) {
            const step = bob.run(40);
            if (step.status === 'done') bobDone = true;
            else assert.equal(step.status, 'yield');
          }
          slices += 1;
        }
        assert.ok(slices > 5);
        assert.equal(alice.readResult(), 400);
        assert.equal(bob.readResult(), 200);

        alice.call('bump', [1]);
        assert.equal(alice.run(10_000).status, 'done');
        assert.equal(alice.readResult(), 401);
        bob.call('current');
        assert.equal(bob.run(10_000).status, 'done');
        assert.equal(bob.readResult(), 200);

        const gc = alice.collect();
        assert.ok(gc.afterBytes <= gc.beforeBytes);
        assert.ok(gc.liveHandles >= 0);
      } finally {
        bob.close();
        alice.close();
        engine.close();
        program.close();
      }
    });
  });

  describe(`[${label}] host protocol v1: sync, async, timers, notifications, and hooks`, () => {
    test('drive() wires clock, random, console, timers, sync/async requests, and notifications', async () => {
      const ts = await load();
      const program = ts.compile(
        `
        import { request, requestAsync, notify } from "tinyscript:host";

        export async function checkout(orderID: string) {
          const started = Date.now();
          const nonce = Math.random();
          const price = request("catalog.price", [orderID]);
          console.log("pricing " + orderID + " = " + price);

          const cancelled = setTimeout(() => notify("timer.bad", []), 5);
          clearTimeout(cancelled);

          const [tax, shipping] = await Promise.all([
            requestAsync("tax.quote", [price]),
            requestAsync("shipping.quote", [orderID]),
          ]);

          await new Promise((resolve) => setTimeout(resolve, 10));
          notify("order.quoted", [orderID, price + tax + shipping]);
          return { started, nonce, total: price + tax + shipping };
        }
      `,
        { typescript: true },
      );
      const engine = ts.openEngine();
      const session = engine.openSession(program);
      const logs = [];
      const notifications = [];
      const timers = new Map();
      let timerSeq = 1;
      let cancelledCount = 0;

      try {
        session.call('checkout', ['ord-9']);
        const result = await session.drive({
          fuel: 5_000_000,
          sliceFuel: 50_000,
          clock: () => 1733800000000,
          random: () => 0.25,
          console: (line) => logs.push(line),
          timers: {
            set(delay, fire) {
              const id = timerSeq++;
              const handle = setTimeout(() => {
                timers.delete(id);
                fire();
              }, delay);
              timers.set(id, handle);
              return id;
            },
            cancel(id) {
              const handle = timers.get(id);
              if (handle !== undefined) {
                clearTimeout(handle);
                timers.delete(id);
                cancelledCount += 1;
              }
            },
          },
          onRequest(method, args) {
            assert.equal(method, 'catalog.price');
            assert.deepEqual(args, ['ord-9']);
            return 1000;
          },
          async onAsyncRequest(method, args) {
            await new Promise((resolve) => setTimeout(resolve, 5));
            if (method === 'tax.quote') return args[0] * 0.1;
            if (method === 'shipping.quote') return 250;
            throw new RangeError(`unknown method ${method}`);
          },
          onNotify(method, args) {
            if (method === 'order.quoted' || method === 'timer.bad') {
              notifications.push({ method, args });
            }
          },
        });

        assert.deepEqual(result, { started: 1733800000000, nonce: 0.25, total: 1350 });
        assert.deepEqual(logs, ['pricing ord-9 = 1000']);
        assert.equal(cancelledCount, 1);
        assert.deepEqual(notifications, [{ method: 'order.quoted', args: ['ord-9', 1350] }]);
      } finally {
        session.close();
        engine.close();
        program.close();
      }
    });

    test('supports top-level await (WAITING) and hostHooks (compileStrings, promiseRejection)', async () => {
      const ts = await load();
      const tlaProgram = ts.compile(`
        import { requestAsync } from "tinyscript:host";
        const rate = await requestAsync("fx.rate", ["AUD"]);
        export function convert(amount) { return amount * rate; }
      `);
      const hookProgram = ts.compile(`
        export function tryEval() {
          return eval("1 + 2");
        }
        export function rejectUnhandled() {
          Promise.reject(new RangeError("dropped"));
          return "ok";
        }
      `);

      const engine = ts.openEngine({
        hostHooks: { compileStrings: true, promiseRejection: true },
      });
      const s1 = engine.openSession(tlaProgram);
      const s2 = engine.openSession(hookProgram);

      try {
        s1.call('convert', [10]);
        const converted = await s1.drive({
          async onAsyncRequest(method, args) {
            assert.equal(method, 'fx.rate');
            assert.deepEqual(args, ['AUD']);
            return 1.5;
          },
        });
        assert.equal(converted, 15);

        s2.call('tryEval');
        await assert.rejects(
          () => s2.drive({ onCompileAllow: () => false }),
          (error) => error instanceof TinyscriptError && error.kind === 'thrown' && error.exception.name === 'EvalError',
        );

        s2.call('tryEval');
        const allowed = await s2.drive({ onCompileAllow: () => true });
        assert.equal(allowed, 3);

        const rejections = [];
        s2.call('rejectUnhandled');
        const ok = await s2.drive({
          onPromiseRejection: (entries) => rejections.push(...entries),
        });
        assert.equal(ok, 'ok');
        assert.equal(rejections.length, 1);
        assert.equal(rejections[0][1], 'reject');
      } finally {
        s2.close();
        s1.close();
        engine.close();
        hookProgram.close();
        tlaProgram.close();
      }
    });

    test('drive() refuses missing clock/random hooks instead of reading host defaults', async () => {
      const ts = await load();
      const program = ts.compile('export function now() { return Date.now(); }');
      const engine = ts.openEngine();
      const session = engine.openSession(program);
      try {
        session.call('now');
        await assert.rejects(
          () => session.drive(),
          (error) => error instanceof TinyscriptError && error.kind === 'unsupported',
        );
      } finally {
        session.close();
        engine.close();
        program.close();
      }
    });

    test('supports timeZone rules for Date local offsets', async () => {
      const ts = await load();
      const program = ts.compile('export function offset(ms) { return new Date(ms).getTimezoneOffset(); }');
      const engine = ts.openEngine();
      const session = engine.openSession(program, {
        timeZone: { initialOffset: 10 * 60 * 60 * 1000, transitions: [] },
      });
      try {
        session.call('offset', [1700000000000]);
        assert.equal(session.run(100_000).status, 'done');
        assert.equal(session.readResult(), -600);
      } finally {
        session.close();
        engine.close();
        program.close();
      }
    });
  });

  describe(`[${label}] session offloading, disk persistence, and reload validation`, () => {
    test('offloads a fuel-paused session to disk, closes it, and reloads to completion', async () => {
      const ts = await load();
      const program = ts.compile(`
        let state = { tag: "order-7", running: 0 };
        export function accumulate(limit) {
          for (let i = 1; i <= limit; i++) {
            state.running += i;
          }
          return { tag: state.tag, total: state.running };
        }
      `);
      const engine = ts.openEngine();
      const session = engine.openSession(program);
      const dir = await mkdtemp(join(tmpdir(), 'tinyscript-offload-'));
      const path = join(dir, 'session.bin');

      try {
        session.call('accumulate', [500]);
        const paused = session.run(60);
        assert.equal(paused.status, 'yield');

        const snap = session.offload();
        await writeFile(path, snap);
        session.close();
        const next = engine.reload(program, await readFile(path));

        assert.equal(session.closed, true);
        const finished = next.run(10_000_000);
        assert.equal(finished.status, 'done');
        assert.deepEqual(next.readResult(), { tag: 'order-7', total: 125250 });
        next.close();
      } finally {
        if (!session.closed) session.close();
        engine.close();
        program.close();
        await rm(dir, { recursive: true, force: true });
      }
    });

    test('offloads a session parked on a host request and resumes on a different engine', async () => {
      const ts = await load();
      const program = ts.compile(
        `
        import { request } from "tinyscript:host";
        export function quote(sku: string) {
          const base = request("catalog.price", [sku]);
          return { sku, total: base * 2 };
        }
      `,
        { typescript: true },
      );
      const engineA = ts.openEngine();
      const engineB = ts.openEngine();
      const session = engineA.openSession(program);

      try {
        session.call('quote', ['sku-9']);
        const parked = session.run(1_000_000);
        assert.equal(parked.status, 'effect');
        assert.equal(parked.frame.method, 'catalog.price');

        const bytes = session.offload({ collect: false });
        session.close();

        const reloaded = engineB.reload(program, bytes);
        reloaded.reply(parked.requestID, 210);
        const done = reloaded.run(1_000_000);
        assert.equal(done.status, 'done');
        assert.deepEqual(reloaded.readResult(), { sku: 'sku-9', total: 420 });
        reloaded.close();
      } finally {
        if (!session.closed) session.close();
        engineB.close();
        engineA.close();
        program.close();
      }
    });

    test('authenticates offloads with scopeKey and rejects stale or tampered bytes', async () => {
      const ts = await load();
      const programA = ts.compile('export function value() { return 1; }');
      const programB = ts.compile('export function value() { return 2; }');
      const engine = ts.openEngine();
      const session = engine.openSession(programA);
      const scopeKey = new Uint8Array(32).fill(0x5a);
      const wrongKey = new Uint8Array(32).fill(0xa5);

      try {
        session.call('value');
        assert.equal(session.run(100_000).status, 'done');
        const bytes = session.offload({ scopeKey });
        session.close();

        const ok = engine.reload(programA, bytes, { scopeKey });
        assert.equal(ok.readResult(), 1);
        ok.close();

        assert.throws(
          () => engine.reload(programB, bytes, { scopeKey }),
          (error) => error instanceof TinyscriptError && error.kind === 'stale',
        );

        assert.throws(
          () => engine.reload(programA, bytes, { scopeKey: wrongKey }),
          (error) => error instanceof TinyscriptError && error.kind === 'stale',
        );

        assert.throws(
          () => engine.reload(programA, bytes),
          (error) => error instanceof TinyscriptError && error.kind === 'stale',
        );

        const tampered = bytes.slice();
        tampered[tampered.length - 1] ^= 0xff;
        assert.throws(
          () => engine.reload(programA, tampered, { scopeKey }),
          (error) => error instanceof TinyscriptError && (error.kind === 'invalid' || error.kind === 'stale'),
        );

        assert.throws(
          () => engine.reload(programA, bytes.slice(0, 8), { scopeKey }),
          (error) => error instanceof TinyscriptError && error.kind === 'invalid',
        );

        assert.throws(() => engine.reload(programA, bytes, { scopeKey: new Uint8Array(16) }), TypeError);
      } finally {
        if (!session.closed) session.close();
        engine.close();
        programB.close();
        programA.close();
      }
    });
  });

  describe(`[${label}] CBOR codec strictness and lifecycle guards`, () => {
    test('round-trips every host protocol v1 value type and guards __proto__', () => {
      const sample = {
        undef: undefined,
        nil: null,
        yes: true,
        no: false,
        int: -42,
        float: 3.5,
        negZero: -0,
        nan: NaN,
        inf: Infinity,
        big: 123456789012345678901234567890n,
        negBig: -987654321098765432109876543210n,
        text: 'hello 🚀',
        bytes: new Uint8Array([1, 2, 3, 255]),
        nested: [1, { ok: true }],
      };
      const encoded = encodeCBOR(sample);
      const decoded = decodeCBOR(encoded);
      assert.equal(decoded.undef, undefined);
      assert.equal(decoded.nil, null);
      assert.equal(decoded.yes, true);
      assert.equal(decoded.no, false);
      assert.equal(decoded.int, -42);
      assert.equal(decoded.float, 3.5);
      assert.ok(Object.is(decoded.negZero, -0));
      assert.ok(Number.isNaN(decoded.nan));
      assert.equal(decoded.inf, Infinity);
      assert.equal(decoded.big, 123456789012345678901234567890n);
      assert.equal(decoded.negBig, -987654321098765432109876543210n);
      assert.equal(decoded.text, 'hello 🚀');
      assert.deepEqual(decoded.bytes, new Uint8Array([1, 2, 3, 255]));
      assert.deepEqual(decoded.nested, [1, { ok: true }]);

      const protoMap = decodeCBOR(encodeCBOR({ ['__proto__']: { polluted: true } }));
      assert.equal(Object.getPrototypeOf(protoMap), Object.prototype);
      assert.deepEqual(Object.getOwnPropertyDescriptor(protoMap, '__proto__').value, { polluted: true });
      assert.equal(({}).polluted, undefined);
    });

    test('rejects invalid CBOR (indefinite length, non-minimal, trailing bytes, cycles, depth)', () => {
      assert.throws(() => decodeCBOR(new Uint8Array([0x9f, 0xff])), CBORError);
      assert.throws(() => decodeCBOR(new Uint8Array([0x18, 0x05])), CBORError);
      assert.throws(() => decodeCBOR(new Uint8Array([0x01, 0x02])), CBORError);
      assert.throws(() => decodeCBOR(new Uint8Array([0x61, 0xff])), CBORError);

      const cyclic = {};
      cyclic.self = cyclic;
      assert.throws(() => encodeCBOR(cyclic), CBORError);

      let deep = 1;
      for (let i = 0; i < 70; i += 1) deep = [deep];
      assert.throws(() => encodeCBOR(deep), CBORError);

      const req = encodeCBOR([FRAME_KIND.REQUEST, 7, 'catalog.get', ['sku-1']]);
      assert.deepEqual(decodeFrame(req), {
        kind: 'request',
        kindCode: 0,
        requestID: 7,
        method: 'catalog.get',
        args: ['sku-1'],
      });
      assert.deepEqual(decodeCBOR(encodeReply(7, { ok: true })), [2, 7, { ok: true }]);
      assert.deepEqual(decodeCBOR(encodeThrownReply(7, new RangeError('bad'))), [
        3,
        7,
        { name: 'RangeError', message: 'bad' },
      ]);
    });

    test('enforces close order, closed guards, cross-instance isolation, and Symbol.dispose', async () => {
      const tsA = await load();
      const tsB = await load();
      const progA = tsA.compile('export function f() { return 1; }');
      const engineA = tsA.openEngine();
      const engineB = tsB.openEngine();

      assert.throws(() => engineB.openSession(progA), TypeError);

      const session = engineA.openSession(progA);
      assert.throws(() => progA.close(), TypeError);
      assert.throws(() => engineA.close(), TypeError);

      session.close();
      session.close();
      assert.throws(() => session.call('f'), TypeError);

      engineA.close();
      engineA.close();
      assert.throws(() => engineA.openSession(progA), TypeError);

      progA.close();
      progA.close();
      assert.throws(() => progA.disassemble(), TypeError);

      engineB[Symbol.dispose]();
      assert.equal(engineB.closed, true);
    });
  });
}
