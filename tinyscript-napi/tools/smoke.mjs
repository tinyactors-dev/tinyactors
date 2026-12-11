// Smoke test for an installed @tinyactors/tinyscript tarball (run outside the
// repository under Node.js and Bun with LD_BIND_NOW=1): verifies ".", "./node",
// and "./wasm" import by package name, compile TypeScript, preempt on fuel,
// offload to disk, reload, and run precompiled .tsb images across backends.
import assert from 'node:assert/strict';
import { readFile, writeFile } from 'node:fs/promises';
import * as rootEntry from '@tinyactors/tinyscript';
import * as nodeEntry from '@tinyactors/tinyscript/node';
import * as wasmEntry from '@tinyactors/tinyscript/wasm';

const SOURCE = `
  let acc = 0;
  export function sum(n: number): number {
    for (let i = 1; i <= n; i++) acc += i;
    return acc;
  }
`;

async function verifyEntry(name, entry, expectedBackend, file) {
  const ts = await entry.load();
  assert.equal(ts.backend, expectedBackend, `${name}: expected backend ${expectedBackend}`);
  assert.match(ts.version, /^\d+\.\d+\.\d+$/);
  assert.equal(ts.hostProtocolVersion, 1);
  assert.equal(ts.hasCompiler, true);

  const program = ts.compile(SOURCE, { filename: 'sum.ts' });
  const engine = ts.openEngine();
  const session = engine.openSession(program);
  session.call('sum', [100]);
  const paused = session.run(40);
  assert.equal(paused.status, 'yield');

  const snap = session.offload();
  await writeFile(file, snap);
  session.close();

  const next = engine.reload(program, await readFile(file));
  assert.equal(next.run(10_000_000).status, 'done');
  assert.equal(next.readResult(), 5050);
  const tsb = program.image;

  next.close();
  engine.close();
  program.close();

  const rt = await entry.loadRuntime();
  assert.equal(rt.backend, expectedBackend);
  assert.equal(rt.hasCompiler, false);
  const rtProg = rt.loadImage(tsb);
  const rtEng = rt.openEngine();
  const rtSes = rtEng.openSession(rtProg);
  rtSes.call('sum', [10]);
  assert.equal(rtSes.run(10_000_000).status, 'done');
  assert.equal(rtSes.readResult(), 55);
  rtSes.close();
  rtEng.close();
  rtProg.close();

  return tsb;
}

const rootBytes = await verifyEntry('.', rootEntry, 'node', 'session-root.bin');
const nodeBytes = await verifyEntry('./node', nodeEntry, 'node', 'session-node.bin');
const wasmBytes = await verifyEntry('./wasm', wasmEntry, 'wasm', 'session-wasm.bin');

// Synchronous open() works on native entries.
const syncTS = nodeEntry.open();
assert.equal(syncTS.backend, 'node');
const syncProg = syncTS.loadImage(wasmBytes);
const syncEng = syncTS.openEngine();
const syncSes = syncEng.openSession(syncProg);
syncSes.call('sum', [5]);
assert.equal(syncSes.run(100_000).status, 'done');
assert.equal(syncSes.readResult(), 15);
syncSes.close();
syncEng.close();
syncProg.close();

// Cross-backend .tsb portability: image compiled on native runs on WASM runtime.
const wasmRT = await wasmEntry.loadRuntime();
const p = wasmRT.loadImage(nodeBytes);
const e = wasmRT.openEngine();
const s = e.openSession(p);
s.call('sum', [10]);
assert.equal(s.run(100_000).status, 'done');
assert.equal(s.readResult(), 55);
s.close();
e.close();
p.close();

assert.ok(rootBytes.length > 0);
console.log(`smoke: ok (${typeof Bun !== 'undefined' ? 'bun' : 'node'} ${process.version}, ., ./node, ./wasm, cross-backend .tsb)`);
