// Strict definite-length minimal CBOR codec for tinyscript's host protocol v1.
// Zero dependencies; implements every framing and value rule in spec/host-protocol.xml.

import { frames } from "./generated.mjs";

const UTF8_DECODER = new TextDecoder("utf-8", { fatal: true });
const UTF8_ENCODER = new TextEncoder();

const MAX_SAFE = 9007199254740991n;
const MIN_WIDTH_VALUE = [24n, 256n, 65536n, 4294967296n];

export class CBORError extends Error {
  constructor(message) {
    super(message);
    this.name = "CBORError";
  }
}

export function hexToBytes(hex) {
  if (typeof hex !== "string" || hex.length % 2 !== 0 || !/^[0-9a-f]*$/.test(hex)) {
    throw new CBORError("invalid hex input");
  }
  const out = new Uint8Array(hex.length / 2);
  for (let i = 0; i < out.length; i += 1) {
    out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

export function bytesToHex(bytes) {
  let out = "";
  for (let i = 0; i < bytes.length; i += 1) {
    out += bytes[i].toString(16).padStart(2, "0");
  }
  return out;
}

function writeHead(chunks, major, value) {
  const v = BigInt(value);
  if (v < 0n) throw new CBORError("negative CBOR head argument");
  const prefix = major << 5;
  if (v < 24n) {
    chunks.push(Uint8Array.of(prefix | Number(v)));
    return;
  }
  if (v <= 0xffn) {
    chunks.push(Uint8Array.of(prefix | 24, Number(v)));
    return;
  }
  if (v <= 0xffffn) {
    const buf = new Uint8Array(3);
    buf[0] = prefix | 25;
    new DataView(buf.buffer).setUint16(1, Number(v), false);
    chunks.push(buf);
    return;
  }
  if (v <= 0xffffffffn) {
    const buf = new Uint8Array(5);
    buf[0] = prefix | 26;
    new DataView(buf.buffer).setUint32(1, Number(v), false);
    chunks.push(buf);
    return;
  }
  if (v <= 0xffffffffffffffffn) {
    const buf = new Uint8Array(9);
    buf[0] = prefix | 27;
    new DataView(buf.buffer).setBigUint64(1, v, false);
    chunks.push(buf);
    return;
  }
  throw new CBORError("CBOR head exceeds u64");
}

function bigintToMinimalBytes(magnitude) {
  if (magnitude === 0n) return new Uint8Array(0);
  const parts = [];
  let n = magnitude;
  while (n > 0n) {
    parts.push(Number(n & 0xffn));
    n >>= 8n;
  }
  parts.reverse();
  return Uint8Array.from(parts);
}

function writeValue(chunks, value, seen) {
  if (value === undefined) {
    chunks.push(Uint8Array.of(0xf7));
    return;
  }
  if (value === null) {
    chunks.push(Uint8Array.of(0xf6));
    return;
  }
  if (typeof value === "boolean") {
    chunks.push(Uint8Array.of(value ? 0xf5 : 0xf4));
    return;
  }
  if (typeof value === "number") {
    if (Number.isSafeInteger(value) && !Object.is(value, -0)) {
      if (value >= 0) writeHead(chunks, 0, BigInt(value));
      else writeHead(chunks, 1, -1n - BigInt(value));
      return;
    }
    const buf = new Uint8Array(9);
    buf[0] = 0xfb;
    const view = new DataView(buf.buffer);
    if (Number.isNaN(value)) view.setBigUint64(1, 0x7ff8000000000000n, false);
    else view.setFloat64(1, value, false);
    chunks.push(buf);
    return;
  }
  if (typeof value === "bigint") {
    const negative = value < 0n;
    const magnitude = negative ? -1n - value : value;
    const bytes = bigintToMinimalBytes(magnitude);
    writeHead(chunks, 6, negative ? 3n : 2n);
    writeHead(chunks, 2, BigInt(bytes.length));
    if (bytes.length > 0) chunks.push(bytes);
    return;
  }
  if (typeof value === "string") {
    const encoded = UTF8_ENCODER.encode(value);
    writeHead(chunks, 3, BigInt(encoded.length));
    if (encoded.length > 0) chunks.push(encoded);
    return;
  }
  if (value instanceof Uint8Array) {
    writeHead(chunks, 2, BigInt(value.length));
    if (value.length > 0) chunks.push(value);
    return;
  }
  if (typeof value === "object") {
    if (seen.has(value)) throw new CBORError("cyclic object");
    seen.add(value);
    try {
      if (Array.isArray(value)) {
        writeHead(chunks, 4, BigInt(value.length));
        for (let i = 0; i < value.length; i += 1) {
          writeValue(chunks, value[i], seen);
        }
        return;
      }
      const keys = Object.keys(value);
      writeHead(chunks, 5, BigInt(keys.length));
      for (const key of keys) {
        writeValue(chunks, key, seen);
        writeValue(chunks, value[key], seen);
      }
      return;
    } finally {
      seen.delete(value);
    }
  }
  throw new CBORError(`unsupported value type: ${typeof value}`);
}

export function encodeCBOR(value) {
  const chunks = [];
  writeValue(chunks, value, new Set());
  let total = 0;
  for (const c of chunks) total += c.length;
  const out = new Uint8Array(total);
  let offset = 0;
  for (const c of chunks) {
    out.set(c, offset);
    offset += c.length;
  }
  return out;
}

function decodeFloat16(bits) {
  const sign = (bits & 0x8000) !== 0 ? -1 : 1;
  const exp = (bits >> 10) & 31;
  const frac = bits & 1023;
  if (exp === 0) return sign * frac * 2 ** -24;
  if (exp === 31) return frac === 0 ? sign * Infinity : NaN;
  return sign * (1 + frac / 1024) * 2 ** (exp - 15);
}

function readHead(state) {
  if (state.offset >= state.bytes.length) throw new CBORError("unexpected end of CBOR");
  const initial = state.bytes[state.offset++];
  const major = initial >> 5;
  const info = initial & 31;
  if (info < 24) return { major, value: BigInt(info), info };
  if (info > 27) throw new CBORError("indefinite-length or reserved CBOR additional info");
  const width = 1 << (info - 24);
  if (state.offset + width > state.bytes.length) throw new CBORError("truncated CBOR head");
  let value = 0n;
  for (let i = 0; i < width; i += 1) {
    value = (value << 8n) | BigInt(state.bytes[state.offset++]);
  }
  if (major !== 7 && value < MIN_WIDTH_VALUE[info - 24]) {
    throw new CBORError("non-minimal CBOR integer encoding");
  }
  return { major, value, info };
}

function readItem(state, options) {
  if (state.offset >= state.bytes.length) throw new CBORError("unexpected end of CBOR");
  const first = state.bytes[state.offset];
  if (first >= 0xf4 && first <= 0xf7) {
    state.offset += 1;
    if (first === 0xf4) return false;
    if (first === 0xf5) return true;
    if (first === 0xf6) return null;
    return undefined;
  }
  if (first === 0xf9) {
    if (state.offset + 3 > state.bytes.length) throw new CBORError("truncated float16");
    const bits = (state.bytes[state.offset + 1] << 8) | state.bytes[state.offset + 2];
    state.offset += 3;
    return decodeFloat16(bits);
  }
  if (first === 0xfa) {
    if (state.offset + 5 > state.bytes.length) throw new CBORError("truncated float32");
    const view = new DataView(state.bytes.buffer, state.bytes.byteOffset + state.offset + 1, 4);
    state.offset += 5;
    return view.getFloat32(0, false);
  }
  if (first === 0xfb) {
    if (state.offset + 9 > state.bytes.length) throw new CBORError("truncated float64");
    const view = new DataView(state.bytes.buffer, state.bytes.byteOffset + state.offset + 1, 8);
    state.offset += 9;
    return view.getFloat64(0, false);
  }
  const { major, value } = readHead(state);
  if (major === 0) {
    return value <= MAX_SAFE ? Number(value) : value;
  }
  if (major === 1) {
    return value <= MAX_SAFE - 1n ? -1 - Number(value) : -1n - value;
  }
  if (major === 2) {
    const length = Number(value);
    if (value > BigInt(state.bytes.length - state.offset)) throw new CBORError("truncated byte string");
    const slice = state.bytes.slice(state.offset, state.offset + length);
    state.offset += length;
    if (!options.allowBytes) throw new CBORError("byte string unsupported in structured CBOR");
    return slice;
  }
  if (major === 3) {
    const length = Number(value);
    if (value > BigInt(state.bytes.length - state.offset)) throw new CBORError("truncated text string");
    const slice = state.bytes.subarray(state.offset, state.offset + length);
    state.offset += length;
    try {
      return UTF8_DECODER.decode(slice);
    } catch {
      throw new CBORError("invalid UTF-8 in text string");
    }
  }
  if (major === 4) {
    if (value > BigInt(state.bytes.length - state.offset)) throw new CBORError("array length exceeds remaining bytes");
    const length = Number(value);
    const out = new Array(length);
    for (let i = 0; i < length; i += 1) {
      out[i] = readItem(state, options);
    }
    return out;
  }
  if (major === 5) {
    if (value * 2n > BigInt(state.bytes.length - state.offset)) throw new CBORError("map length exceeds remaining bytes");
    const length = Number(value);
    const out = Object.create(null);
    const seenKeys = new Set();
    for (let i = 0; i < length; i += 1) {
      if (state.offset >= state.bytes.length || (state.bytes[state.offset] >> 5) !== 3) {
        throw new CBORError("map key must be a UTF-8 text string");
      }
      const key = readItem(state, options);
      if (seenKeys.has(key)) throw new CBORError(`duplicate map key: ${key}`);
      seenKeys.add(key);
      out[key] = readItem(state, options);
    }
    return out;
  }
  if (major === 6) {
    if (value !== 2n && value !== 3n) throw new CBORError(`unsupported CBOR tag: ${value}`);
    if (state.offset >= state.bytes.length || (state.bytes[state.offset] >> 5) !== 2) {
      throw new CBORError("bignum tag must wrap a byte string");
    }
    const inner = readItem(state, { ...options, allowBytes: true });
    if (inner.length > 0 && inner[0] === 0) {
      throw new CBORError("non-minimal bignum magnitude with leading zero byte");
    }
    let magnitude = 0n;
    for (let i = 0; i < inner.length; i += 1) {
      magnitude = (magnitude << 8n) | BigInt(inner[i]);
    }
    return value === 2n ? magnitude : -1n - magnitude;
  }
  throw new CBORError(`unsupported CBOR major type ${major}`);
}

export function decodeCBOR(bytes, options = {}) {
  const state = { bytes, offset: 0 };
  const value = readItem(state, { allowBytes: Boolean(options.allowBytes) });
  if (state.offset !== bytes.length) {
    throw new CBORError("trailing bytes after CBOR item");
  }
  return value;
}

export function decodeRequestFrame(bytes) {
  const frame = decodeCBOR(bytes, { allowBytes: true });
  if (!Array.isArray(frame) || frame.length !== 4) {
    throw new CBORError("request frame must be a 4-element array");
  }
  const [version, requestID, method, args] = frame;
  if (version !== 1) throw new CBORError(`unsupported protocol version: ${version}`);
  if (typeof requestID !== "number" && typeof requestID !== "bigint") {
    throw new CBORError("the request ID must be an unsigned integer");
  }
  if (BigInt(requestID) < 1n) throw new CBORError("the request ID must be >= 1");
  if (typeof method !== "string" || method.length === 0) {
    throw new CBORError("method must be a non-empty UTF-8 text string");
  }
  if (!Array.isArray(args)) throw new CBORError("arguments must be an array");
  if (method !== "console.write") {
    // Re-validate arguments strictly without raw byte strings for structured methods.
    assertNoRawBytes(args);
  }
  return { version, requestID, method, args };
}

// A version 2 frame, checked against the frame rules generated from spec/host-protocol-v2.xml
// (generated.mjs): its kind, its arity and each field's item and least value. direction is
// "engine-to-host" or "host-to-engine". Gives { kind, requestID (0 for a notification), method,
// args, value }.
export function decodeV2Frame(bytes, direction) {
  const frame = decodeCBOR(bytes, { allowBytes: true });
  if (!Array.isArray(frame) || frame.length === 0) throw new CBORError("a frame is a non-empty array");
  const rule = frames.find((candidate) => candidate.kind === frame[0]);
  if (!rule) throw new CBORError(`unknown frame kind: ${String(frame[0])}`);
  if (rule.direction !== direction) throw new CBORError(`frame kind ${rule.kind} is not ${direction}`);
  if (frame.length !== rule.arity) throw new CBORError(`${rule.id} frame must have ${rule.arity} elements`);
  const out = { kind: rule.kind, requestID: 0 };
  rule.fields.forEach((field, index) => {
    if (index === 0) return;
    const item = frame[index];
    if (field.cbor === "unsigned") {
      if ((typeof item !== "number" || !Number.isInteger(item) || item < 0) && typeof item !== "bigint") {
        throw new CBORError(`${field.name} must be an unsigned integer`);
      }
      if (BigInt(item) < BigInt(field.least)) throw new CBORError(`${field.name} must be >= ${field.least}`);
      out.requestID = item;
    } else if (field.cbor === "text") {
      if (typeof item !== "string" || item.length < field.least) throw new CBORError(`${field.name} must be non-empty UTF-8 text`);
      out.method = item;
    } else if (field.cbor === "array") {
      if (!Array.isArray(item)) throw new CBORError(`${field.name} must be an array`);
      out.args = item;
    } else {
      out.value = item;
    }
  });
  return out;
}

export function decodeV2EngineFrame(bytes) {
  return decodeV2Frame(bytes, "engine-to-host");
}

function assertNoRawBytes(value) {
  if (value instanceof Uint8Array) {
    throw new CBORError("byte strings are only valid in console.write");
  }
  if (Array.isArray(value)) {
    for (const item of value) assertNoRawBytes(item);
  } else if (value && typeof value === "object") {
    for (const key of Object.keys(value)) assertNoRawBytes(value[key]);
  }
}
