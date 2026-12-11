// @tinyactors/tinyscript/node: explicit native Node-API addon entry for
// Node.js 22+ and Bun. Strictly requires the native addon and never silently
// falls back to WebAssembly.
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
} from './lib/shared.mjs';
import { createNativeDriver, loadNativeAddon } from './lib/native-driver.mjs';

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

export function open() {
  return createTinyscript(createNativeDriver(loadNativeAddon(), { hasCompiler: true }));
}

export function openRuntime() {
  return createTinyscript(createNativeDriver(loadNativeAddon(), { hasCompiler: false }));
}

export async function load(source) {
  if (source !== undefined) {
    throw new TypeError(
      '@tinyactors/tinyscript/node load() uses the native addon and takes no WebAssembly source; ' +
        'use @tinyactors/tinyscript/wasm to load a custom WebAssembly module',
    );
  }
  return open();
}

export async function loadRuntime(source) {
  if (source !== undefined) {
    throw new TypeError(
      '@tinyactors/tinyscript/node loadRuntime() uses the native addon and takes no WebAssembly source; ' +
        'use @tinyactors/tinyscript/wasm to load a custom WebAssembly module',
    );
  }
  return openRuntime();
}
