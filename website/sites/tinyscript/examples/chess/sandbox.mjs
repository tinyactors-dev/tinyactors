const FUEL_BUDGET = 100_000_000;
const MAX_STEP_ITERATIONS = 1000;

const STATUS_YIELD = 5;
const STATUS_EFFECT = 6;
const STATUS_NOTIFY = 10;

// Host protocol frame tags (tinyscript/spec/host-protocol.xml, version 1)
const FRAME_SYNC_REQUEST = 0;
const FRAME_ASYNC_REQUEST = 1;
const FRAME_REPLY_VALUE = 2;
const FRAME_NOTIFY = 4;

const encoder = new TextEncoder();
const decoder = new TextDecoder();

function encodeUint(major, value, out) {
  const prefix = major << 5;
  if (value < 24) out.push(prefix | value);
  else if (value < 0x100) out.push(prefix | 24, value);
  else if (value < 0x10000) out.push(prefix | 25, (value >> 8) & 0xff, value & 0xff);
  else out.push(prefix | 26, (value >>> 24) & 0xff, (value >>> 16) & 0xff, (value >>> 8) & 0xff, value & 0xff);
}

function encodeCBORValue(value, out) {
  if (value === null || value === undefined) { out.push(0xf6); return; }
  if (typeof value === "boolean") { out.push(value ? 0xf5 : 0xf4); return; }
  if (typeof value === "number") {
    if (Number.isInteger(value) && value >= 0) { encodeUint(0, value, out); return; }
    if (Number.isInteger(value) && value < 0) { encodeUint(1, -1 - value, out); return; }
    out.push(0xfb);
    const buf = new ArrayBuffer(8);
    new DataView(buf).setFloat64(0, value, false);
    for (const byte of new Uint8Array(buf)) out.push(byte);
    return;
  }
  if (typeof value === "string") {
    const bytes = encoder.encode(value);
    encodeUint(3, bytes.length, out);
    for (const byte of bytes) out.push(byte);
    return;
  }
  if (Array.isArray(value)) {
    encodeUint(4, value.length, out);
    for (const item of value) encodeCBORValue(item, out);
    return;
  }
  const entries = Object.entries(value).filter(([, val]) => val !== undefined);
  encodeUint(5, entries.length, out);
  for (const [key, val] of entries) {
    encodeCBORValue(key, out);
    encodeCBORValue(val, out);
  }
}

export function encodeCBOR(value) {
  const out = [];
  encodeCBORValue(value, out);
  return new Uint8Array(out);
}

export function decodeCBOR(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let pos = 0;

  function readUint(info) {
    if (info < 24) return info;
    if (info === 24) return bytes[pos++];
    if (info === 25) { const v = view.getUint16(pos, false); pos += 2; return v; }
    if (info === 26) { const v = view.getUint32(pos, false); pos += 4; return v; }
    if (info === 27) {
      const hi = view.getUint32(pos, false);
      const lo = view.getUint32(pos + 4, false);
      pos += 8;
      return hi * 4294967296 + lo;
    }
    throw new Error(`unsupported CBOR additional info ${info}`);
  }

  function read() {
    const initial = bytes[pos++];
    const major = initial >> 5;
    const info = initial & 0x1f;
    if (major === 0) return readUint(info);
    if (major === 1) return -1 - readUint(info);
    if (major === 2) {
      const len = readUint(info);
      const slice = bytes.subarray(pos, pos + len);
      pos += len;
      return slice;
    }
    if (major === 3) {
      const len = readUint(info);
      const text = decoder.decode(bytes.subarray(pos, pos + len));
      pos += len;
      return text;
    }
    if (major === 4) {
      const len = readUint(info);
      const arr = [];
      for (let i = 0; i < len; i++) arr.push(read());
      return arr;
    }
    if (major === 5) {
      const len = readUint(info);
      const obj = {};
      for (let i = 0; i < len; i++) {
        const key = read();
        obj[key] = read();
      }
      return obj;
    }
    if (major === 6) { readUint(info); return read(); }
    if (major === 7) {
      if (info === 20) return false;
      if (info === 21) return true;
      if (info === 22 || info === 23) return null;
      if (info === 26) { const v = view.getFloat32(pos, false); pos += 4; return v; }
      if (info === 27) { const v = view.getFloat64(pos, false); pos += 8; return v; }
      return null;
    }
    return null;
  }

  return read();
}

export function statusHeadline(frame) {
  if (frame.state === "checkmate") {
    return frame.winner === "w" ? "Checkmate — White wins" : "Checkmate — Black wins";
  }
  if (frame.state === "stalemate") return "Stalemate — Draw";
  const side = frame.turn === "w" ? "White to move" : "Black to move";
  return frame.inCheck ? `${side} (in check)` : side;
}

export class ChessSandbox {
  constructor() {
    this.api = null;
    this.pendingID = 0;
    this.imageBytes = 0;
    this.bootMS = 0;
  }

  readOutput() {
    const ptr = this.api.tinyscript_output_data();
    const len = this.api.tinyscript_output_length();
    const kind = this.api.tinyscript_output_kind();
    return { kind, bytes: new Uint8Array(this.api.memory.buffer, ptr, len).slice() };
  }

  async init() {
    const t0 = performance.now();
    const q = new URL(import.meta.url).search;
    const [wasmResp, imageResp] = await Promise.all([
      fetch(`/examples/playground/tinyscript.wasm${q}`),
      fetch(`/examples/chess/chess.tsb${q}`),
    ]);
    if (!wasmResp.ok) throw new Error(`Failed to fetch tinyscript.wasm (${wasmResp.status})`);
    if (!imageResp.ok) throw new Error(`Failed to fetch chess.tsb (${imageResp.status})`);
    const [wasmBytes, imageBuf] = await Promise.all([wasmResp.arrayBuffer(), imageResp.arrayBuffer()]);
    const first = await this.initFromBytes(wasmBytes, new Uint8Array(imageBuf));
    this.bootMS = performance.now() - t0;
    return first;
  }

  async initFromBytes(wasmBytes, image) {
    const t0 = performance.now();
    this.imageBytes = image.length;

    const { instance } = await WebAssembly.instantiate(wasmBytes, {});
    this.api = instance.exports;

    const ptr = this.api.wasm_alloc(image.length, 8);
    if (!ptr) throw new Error("Out of WebAssembly memory");
    new Uint8Array(this.api.memory.buffer, ptr, image.length).set(image);
    const loadStatus = this.api.tinyscript_load_image(ptr, image.length);
    this.api.wasm_free(ptr, image.length, 8);
    if (loadStatus !== 0) {
      throw new Error(decoder.decode(this.readOutput().bytes) || `load failed (${loadStatus})`);
    }
    const startStatus = this.api.tinyscript_start(0);
    if (startStatus !== 0) {
      throw new Error(decoder.decode(this.readOutput().bytes) || `start failed (${startStatus})`);
    }

    const first = this.stepToEffect();
    this.bootMS = performance.now() - t0;
    return first;
  }

  replyValue(reqID, val, wireFrames) {
    const reply = encodeCBOR([FRAME_REPLY_VALUE, reqID, val]);
    const ptr = this.api.wasm_alloc(reply.length, 8);
    if (!ptr) throw new Error("Out of WebAssembly memory");
    new Uint8Array(this.api.memory.buffer, ptr, reply.length).set(reply);
    const status = this.api.tinyscript_reply(ptr, reply.length);
    this.api.wasm_free(ptr, reply.length, 8);
    if (status !== 0) throw new Error(`reply rejected (${status})`);
    if (wireFrames) {
      wireFrames.push({
        tag: FRAME_REPLY_VALUE,
        id: reqID,
        payload: val,
        bytes: reply.length,
        cbor: reply,
      });
    }
  }

  stepToEffect(wireFrames = []) {
    const t0 = performance.now();
    let totalFuel = 0;
    for (let iter = 0; iter < MAX_STEP_ITERATIONS; iter++) {
      const status = this.api.tinyscript_step(FUEL_BUDGET);
      totalFuel += Number(this.api.tinyscript_last_instructions());
      if (status === STATUS_YIELD) continue;
      const out = this.readOutput();
      if (status !== STATUS_EFFECT && status !== STATUS_NOTIFY) {
        const msg = out.kind === 2 ? decoder.decode(out.bytes) : `unexpected status ${status}`;
        throw new Error(msg);
      }
      const packet = decodeCBOR(out.bytes);
      // Host protocol (version 1):
      //   0 = sync request  [0, id, method, args]
      //   1 = async request [1, id, method, args]
      //   4 = notification  [4, method, args]
      const kind = Array.isArray(packet) ? packet[0] : -1;
      const isNotify = status === STATUS_NOTIFY || kind === FRAME_NOTIFY;
      const isRequest = !isNotify && (kind === FRAME_SYNC_REQUEST || kind === FRAME_ASYNC_REQUEST);
      if (!isNotify && !isRequest) {
        throw new Error(`unexpected host protocol frame kind ${kind}`);
      }
      const reqID = isNotify ? 0 : packet[1];
      const method = isNotify ? packet[1] : packet[2];
      const args = isNotify ? packet[2] : packet[3];
      if (method !== "chess.render") {
        wireFrames.push({
          tag: kind,
          id: isNotify ? null : reqID,
          method,
          payload: args,
          bytes: out.bytes.length,
          cbor: out.bytes,
        });
        if (!isNotify) {
          const val = method === "clock.now" ? Date.now() : method === "random.next" ? Math.random() : null;
          this.replyValue(reqID, val, wireFrames);
        }
        continue;
      }
      const elapsedMS = performance.now() - t0;
      const heapBytes = Number(this.api.tinyscript_collect_bytes());
      this.pendingID = reqID;
      wireFrames.push({
        tag: kind,
        id: reqID,
        method,
        payload: args,
        bytes: out.bytes.length,
        cbor: out.bytes,
        elapsedMS,
        fuel: totalFuel,
      });
      return {
        frame: args[0],
        frameKind: kind,
        method,
        reqID,
        cborBytes: out.bytes.length,
        elapsedMS,
        fuel: totalFuel,
        heapBytes,
        wireFrames,
      };
    }
    throw new Error(`sandbox exceeded ${MAX_STEP_ITERATIONS} step iterations without chess.render`);
  }

  send(action) {
    if (!this.api || !this.pendingID) throw new Error("Sandbox not ready");
    const wireFrames = [];
    this.replyValue(this.pendingID, action, wireFrames);
    return this.stepToEffect(wireFrames);
  }
}
