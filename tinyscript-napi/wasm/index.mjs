// @tinyactors/tinyscript/wasm (and browser default "." entry): zero-import
// WebAssembly backend for browsers, Workers, Node.js 22+, and Bun.
import {
  CBORError,
  Engine,
  FRAME_KIND,
  HOST_PROTOCOL_VERSION,
  Program,
  Session,
  Tinyscript,
  TinyscriptError,
  createTinyscript,
  decodeCBOR,
  decodeFrame,
  encodeCBOR,
  encodeReply,
  encodeThrownReply,
} from '../lib/shared.mjs';
import { loadWASMDriver, loadWASMRuntimeDriver } from './lib/wasm-driver.mjs';

export {
  CBORError,
  Engine,
  FRAME_KIND,
  HOST_PROTOCOL_VERSION,
  Program,
  Session,
  Tinyscript,
  TinyscriptError,
  decodeCBOR,
  decodeFrame,
  encodeCBOR,
  encodeReply,
  encodeThrownReply,
};

export async function load(source) {
  return createTinyscript(await loadWASMDriver(source));
}

export async function loadRuntime(source) {
  return createTinyscript(await loadWASMRuntimeDriver(source));
}

export function open() {
  throw new TinyscriptError({
    kind: 'unsupported',
    status: 'unsupported',
    reason: 'open() requires the native Node-API addon; use await load() with WebAssembly',
  });
}

export function openRuntime() {
  throw new TinyscriptError({
    kind: 'unsupported',
    status: 'unsupported',
    reason: 'openRuntime() requires the native Node-API addon; use await loadRuntime() with WebAssembly',
  });
}
