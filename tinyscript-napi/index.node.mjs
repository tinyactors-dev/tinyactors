// @tinyactors/tinyscript (Node.js / Bun default "." entry): uses the native
// Node-API addon when available for this platform and falls back cleanly to
// the bundled zero-import WebAssembly backend on unsupported platforms or when
// an explicit WebAssembly source is passed to load() / loadRuntime().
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
import { createNativeDriver, loadNativeAddon, tryLoadNativeAddon } from './lib/native-driver.mjs';
import { loadWASMDriver, loadWASMRuntimeDriver } from './wasm/lib/wasm-driver.mjs';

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
  if (source === undefined) {
    const addon = tryLoadNativeAddon();
    if (addon !== null) {
      return createTinyscript(createNativeDriver(addon, { hasCompiler: true }));
    }
  }
  return createTinyscript(await loadWASMDriver(source));
}

export async function loadRuntime(source) {
  if (source === undefined) {
    const addon = tryLoadNativeAddon();
    if (addon !== null) {
      return createTinyscript(createNativeDriver(addon, { hasCompiler: false }));
    }
  }
  return createTinyscript(await loadWASMRuntimeDriver(source));
}
