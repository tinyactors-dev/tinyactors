// Runs one bundled real-library benchmark on a JS-hosted engine:
//   node wasm-runner.mjs <engine: quickjs-wasi|djs|tinyscript-wasm> <bundle-or-wasm-path>
// Prints one JSON line: {"checksum":"...","medianMs":...,"minMs":...}
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const __dirname = dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = resolve(__dirname, '../../../../..');
const playgroundRequire = createRequire(new URL('../playground/package.json', import.meta.url));

const HOST_PRELUDE = `
if (typeof console === 'undefined') { globalThis.console = { log(){}, warn(){}, error(){} }; }
if (typeof TextEncoder === 'undefined') {
  globalThis.TextEncoder = class TextEncoder {
    encode(s) {
      const out = new Uint8Array(s.length);
      for (let i = 0; i < s.length; i++) out[i] = s.charCodeAt(i) & 0xff;
      return out;
    }
  };
}
`;

function toScript(src) {
  return src.replace(/\nexport\s*\{\s*main\s*\}\s*;/, '\n');
}

function summarize(checksum, times) {
  times.sort((a, b) => a - b);
  return {
    checksum: String(checksum),
    medianMs: Number(times[5].toFixed(3)),
    minMs: Number(times[0].toFixed(3)),
  };
}

async function runQuickJSWASI(bundlePath) {
  const { QuickJS } = await import(playgroundRequire.resolve('quickjs-wasi'));
  const wasmBytes = readFileSync(playgroundRequire.resolve('quickjs-wasi/quickjs.wasm'));
  const wasm = await WebAssembly.compile(wasmBytes);
  const script = `'use strict';\n${HOST_PRELUDE}\n${toScript(readFileSync(bundlePath, 'utf8'))}\nglobalThis.main = main;`;
  const vm = await QuickJS.create({ wasm, memoryLimit: 128 * 1024 * 1024 });
  vm.evalCode(script, 'bundle.js').dispose();
  const fn = vm.global.getProp('main');
  const h0 = vm.callFunction(fn, vm.undefined);
  const expected = vm.dump(h0);
  h0.dispose();
  vm.callFunction(fn, vm.undefined).dispose();
  const times = [];
  for (let i = 0; i < 11; i++) {
    const t0 = process.hrtime.bigint();
    const h = vm.callFunction(fn, vm.undefined);
    h.dispose();
    const t1 = process.hrtime.bigint();
    times.push(Number(t1 - t0) / 1e6);
  }
  fn.dispose();
  vm.dispose();
  return summarize(expected, times);
}

async function runDjs(bundlePath) {
  const { Sandbox } = await import(playgroundRequire.resolve('@earendil-works/djs'));
  const mod = await Sandbox.defaultModule();
  const script = `${HOST_PRELUDE}\n${toScript(readFileSync(bundlePath, 'utf8'))}\nglobalThis.main = main;`;
  const sandbox = new Sandbox({
    module: mod,
    maxFuel: 2_000_000_000,
    memoryLimit: 128 * 1024 * 1024,
  });
  sandbox.run(script);
  const expected = sandbox.run('return main();');
  sandbox.run('return main();');
  const times = [];
  for (let i = 0; i < 11; i++) {
    const t0 = process.hrtime.bigint();
    sandbox.run('return main();');
    const t1 = process.hrtime.bigint();
    times.push(Number(t1 - t0) / 1e6);
  }
  sandbox.dispose();
  return summarize(expected, times);
}

async function runTinyscriptWASM(wasmPath) {
  const hostMod = await import(pathToFileURL(resolve(REPO_ROOT, 'tinyscript/tests/wasm-host/host.mjs')).href);
  const bytes = readFileSync(wasmPath);
  const runtime = await hostMod.Runtime.load(bytes);
  const host = await runtime.openMerged();
  const expected = host.call('main');
  host.call('main');
  const times = [];
  for (let i = 0; i < 11; i++) {
    const t0 = process.hrtime.bigint();
    host.call('main');
    const t1 = process.hrtime.bigint();
    times.push(Number(t1 - t0) / 1e6);
  }
  return summarize(expected, times);
}

const [engine, targetPath] = process.argv.slice(2);
if (!engine || !targetPath) {
  console.error('usage: node wasm-runner.mjs <quickjs-wasi|djs|tinyscript-wasm> <path>');
  process.exit(2);
}

let out;
if (engine === 'quickjs-wasi') out = await runQuickJSWASI(targetPath);
else if (engine === 'djs') out = await runDjs(targetPath);
else if (engine === 'tinyscript-wasm') out = await runTinyscriptWASM(targetPath);
else {
  console.error(`unknown engine: ${engine}`);
  process.exit(2);
}
console.log(JSON.stringify(out));
process.exit(0);
