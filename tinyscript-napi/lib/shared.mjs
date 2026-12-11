// Shared API, strict Host Protocol v1 CBOR codec, lifecycle guards, and driver
// loop for @tinyactors/tinyscript (".", "./node", and "./wasm").
//
// Contains zero Node.js built-in imports so browsers, bundlers, and Workers
// import it cleanly alongside ./wasm/index.mjs.

// Capture intrinsics once at module load so patched prototypes never interfere
// with CBOR encoding, decoding, or lifecycle state.
const {
  defineProperty,
  freeze: objectFreeze,
  getPrototypeOf,
  is: objectIs,
  keys: objectKeys,
} = Object;
const ObjectPrototype = Object.prototype;
const { isArray } = Array;
const { isFinite: isFiniteNumber, isInteger, isNaN: isNaNNumber, isSafeInteger } = Number;
const BigIntCtor = BigInt;
const Uint8ArrayCtor = Uint8Array;
const DataViewCtor = DataView;
const SetCtor = Set;
const MapCtor = Map;
const PromiseCtor = Promise;
const ErrorCtor = Error;
const TypeErrorCtor = TypeError;
const setAdd = Set.prototype.add;
const setHas = Set.prototype.has;
const setDelete = Set.prototype.delete;
const mapGet = Map.prototype.get;
const mapSet = Map.prototype.set;
const mapDelete = Map.prototype.delete;
const mapValues = Map.prototype.values;
const arrayPush = Array.prototype.push;
const u8Set = Uint8Array.prototype.set;
const u8Slice = Uint8Array.prototype.slice;
const u8Subarray = Uint8Array.prototype.subarray;
const utf8Encoder = new TextEncoder();
const utf8Decoder = new TextDecoder('utf-8');
const utf8FatalDecoder = new TextDecoder('utf-8', { fatal: true });
const disposeSymbol = typeof Symbol.dispose === 'symbol' ? Symbol.dispose : null;

export const HOST_PROTOCOL_VERSION = 1;

export const FRAME_KIND = objectFreeze({
  REQUEST: 0,
  ASYNC_REQUEST: 1,
  REPLY: 2,
  THROWN_REPLY: 3,
  NOTIFICATION: 4,
});

// ta_tinyscript_status values in tinyscript/include/tinyscript.h
export const STATUS_CODE = objectFreeze({
  OK: 0,
  INVALID: 1,
  UNSUPPORTED: 2,
  LIMIT: 3,
  TRAP: 4,
  YIELD: 5,
  EFFECT: 6,
  DONE: 7,
  SUSPENDED: 8,
  THROWN: 9,
  NOTIFY: 10,
  WAITING: 11,
  STALE: 12,
});

const STATUS_NAMES = objectFreeze([
  'ok',
  'invalid',
  'unsupported',
  'limit',
  'trap',
  'yield',
  'effect',
  'done',
  'suspended',
  'thrown',
  'notify',
  'waiting',
  'stale',
]);

const RESUME_KIND = objectFreeze({
  next: 0,
  return: 1,
  throw: 2,
});

const PROMISE_STATES = objectFreeze(['pending', 'fulfilled', 'rejected']);

export const TARGET_BYTECODE = 1;
export const TARGET_WASM = 2;
export const OFFLOAD_DEFAULT = 0;
export const OFFLOAD_NO_COLLECT = 1;
export const HOOK_PROMISE_REJECTION = 1;
export const HOOK_COMPILE_STRINGS = 2;
export const SCOPE_KEY_BYTES = 32;

const MAX_SAFE_BIGINT = 9007199254740991n;
const MIN_WIDTH_VALUE = [24n, 256n, 65536n, 4294967296n];
const CBOR_MAX_DEPTH = 64;

export function statusName(code) {
  return STATUS_NAMES[code] ?? 'invalid';
}

// ---------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------

export class CBORError extends ErrorCtor {
  constructor(message) {
    super(message);
    this.name = 'CBORError';
  }
}

export class TinyscriptError extends ErrorCtor {
  constructor({
    kind,
    status = kind,
    reason,
    source = '',
    offset = 0,
    line = 0,
    column = 0,
    exception = null,
    value = undefined,
  }) {
    const location =
      line > 0
        ? ` at ${source ? `${source}:` : ''}${line}:${column}`
        : source
          ? ` in ${source}${offset > 0 ? `@${offset}` : ''}`
          : '';
    super(`${kind}${location}: ${reason}`);
    this.name = 'TinyscriptError';
    this.kind = kind;
    this.status = status;
    this.reason = reason;
    this.source = source;
    this.offset = offset;
    this.line = line;
    this.column = column;
    this.exception = exception;
    this.value = value;
  }
}

export function diagnosticToError(code, fallbackKind, fallbackReason, reasonText, sourceName, offset) {
  const status = statusName(code);
  const reason = reasonText && reasonText.length > 0 ? reasonText : fallbackReason;
  const source = sourceName ?? '';
  let kind = fallbackKind;
  if (code === STATUS_CODE.STALE) kind = 'stale';
  else if (code === STATUS_CODE.UNSUPPORTED) kind = 'unsupported';
  else if (code === STATUS_CODE.LIMIT) kind = 'limit';
  else if (code === STATUS_CODE.TRAP) kind = 'trap';
  else if (fallbackKind !== 'compile' && code === STATUS_CODE.INVALID) kind = 'invalid';
  return new TinyscriptError({ kind, status, reason, source, offset: offset ?? 0 });
}

// ---------------------------------------------------------------------------
// Strict Host Protocol v1 CBOR Codec (spec/host-protocol.xml)
// ---------------------------------------------------------------------------

function writeHead(chunks, major, value) {
  const v = BigIntCtor(value);
  if (v < 0n) throw new CBORError('negative CBOR head argument');
  const prefix = major << 5;
  if (v < 24n) {
    arrayPush.call(chunks, Uint8ArrayCtor.of(prefix | Number(v)));
    return;
  }
  if (v <= 0xffn) {
    arrayPush.call(chunks, Uint8ArrayCtor.of(prefix | 24, Number(v)));
    return;
  }
  if (v <= 0xffffn) {
    const buffer = new Uint8ArrayCtor(3);
    buffer[0] = prefix | 25;
    new DataViewCtor(buffer.buffer).setUint16(1, Number(v), false);
    arrayPush.call(chunks, buffer);
    return;
  }
  if (v <= 0xffffffffn) {
    const buffer = new Uint8ArrayCtor(5);
    buffer[0] = prefix | 26;
    new DataViewCtor(buffer.buffer).setUint32(1, Number(v), false);
    arrayPush.call(chunks, buffer);
    return;
  }
  if (v <= 0xffffffffffffffffn) {
    const buffer = new Uint8ArrayCtor(9);
    buffer[0] = prefix | 27;
    new DataViewCtor(buffer.buffer).setBigUint64(1, v, false);
    arrayPush.call(chunks, buffer);
    return;
  }
  throw new CBORError('CBOR integer head exceeds uint64');
}

function bigintToMinimalBytes(magnitude) {
  if (magnitude === 0n) return new Uint8ArrayCtor(0);
  const parts = [];
  let n = magnitude;
  while (n > 0n) {
    arrayPush.call(parts, Number(n & 0xffn));
    n >>= 8n;
  }
  const out = new Uint8ArrayCtor(parts.length);
  for (let index = 0; index < parts.length; index += 1) {
    out[index] = parts[parts.length - 1 - index];
  }
  return out;
}

function writeCBORValue(chunks, value, seen, depth) {
  if (value === undefined) {
    arrayPush.call(chunks, Uint8ArrayCtor.of(0xf7));
    return;
  }
  if (value === null) {
    arrayPush.call(chunks, Uint8ArrayCtor.of(0xf6));
    return;
  }
  if (typeof value === 'boolean') {
    arrayPush.call(chunks, Uint8ArrayCtor.of(value ? 0xf5 : 0xf4));
    return;
  }
  if (typeof value === 'number') {
    if (isSafeInteger(value) && !objectIs(value, -0)) {
      if (value >= 0) writeHead(chunks, 0, BigIntCtor(value));
      else writeHead(chunks, 1, -1n - BigIntCtor(value));
      return;
    }
    const buffer = new Uint8ArrayCtor(9);
    buffer[0] = 0xfb;
    const view = new DataViewCtor(buffer.buffer);
    if (isNaNNumber(value)) view.setBigUint64(1, 0x7ff8000000000000n, false);
    else view.setFloat64(1, value, false);
    arrayPush.call(chunks, buffer);
    return;
  }
  if (typeof value === 'bigint') {
    if (depth >= CBOR_MAX_DEPTH) throw new CBORError('CBOR nesting exceeds depth limit');
    const negative = value < 0n;
    const magnitude = negative ? -1n - value : value;
    const bytes = bigintToMinimalBytes(magnitude);
    writeHead(chunks, 6, negative ? 3n : 2n);
    writeHead(chunks, 2, BigIntCtor(bytes.length));
    if (bytes.length > 0) arrayPush.call(chunks, bytes);
    return;
  }
  if (typeof value === 'string') {
    const encoded = utf8Encoder.encode(value);
    writeHead(chunks, 3, BigIntCtor(encoded.length));
    if (encoded.length > 0) arrayPush.call(chunks, encoded);
    return;
  }
  if (value instanceof Uint8ArrayCtor) {
    writeHead(chunks, 2, BigIntCtor(value.length));
    if (value.length > 0) arrayPush.call(chunks, value);
    return;
  }
  if (typeof value === 'object') {
    if (depth >= CBOR_MAX_DEPTH) throw new CBORError('CBOR nesting exceeds depth limit');
    if (setHas.call(seen, value)) throw new CBORError('cannot encode cyclic value');
    setAdd.call(seen, value);
    try {
      if (isArray(value)) {
        writeHead(chunks, 4, BigIntCtor(value.length));
        for (let index = 0; index < value.length; index += 1) {
          writeCBORValue(chunks, value[index], seen, depth + 1);
        }
        return;
      }
      const proto = getPrototypeOf(value);
      if (proto !== null && proto !== ObjectPrototype) {
        throw new CBORError('cannot encode non-plain object in host protocol CBOR');
      }
      const names = objectKeys(value);
      writeHead(chunks, 5, BigIntCtor(names.length));
      for (let index = 0; index < names.length; index += 1) {
        const key = names[index];
        writeCBORValue(chunks, key, seen, depth + 1);
        writeCBORValue(chunks, value[key], seen, depth + 1);
      }
      return;
    } finally {
      setDelete.call(seen, value);
    }
  }
  throw new CBORError(`cannot encode value of type ${typeof value}`);
}

export function encodeCBOR(value) {
  const chunks = [];
  writeCBORValue(chunks, value, new SetCtor(), 0);
  let total = 0;
  for (let index = 0; index < chunks.length; index += 1) total += chunks[index].length;
  const out = new Uint8ArrayCtor(total);
  let offset = 0;
  for (let index = 0; index < chunks.length; index += 1) {
    u8Set.call(out, chunks[index], offset);
    offset += chunks[index].length;
  }
  return out;
}

function decodeFloat16(bits) {
  const sign = (bits & 0x8000) !== 0 ? -1 : 1;
  const exponent = (bits >> 10) & 31;
  const fraction = bits & 1023;
  if (exponent === 0) return sign * fraction * 2 ** -24;
  if (exponent === 31) return fraction === 0 ? sign * Infinity : NaN;
  return sign * (1 + fraction / 1024) * 2 ** (exponent - 15);
}

function readHead(state) {
  if (state.offset >= state.bytes.length) throw new CBORError('unexpected end of CBOR');
  const initial = state.bytes[state.offset++];
  const major = initial >> 5;
  const info = initial & 31;
  if (info < 24) return { major, value: BigIntCtor(info) };
  if (info > 27) throw new CBORError('indefinite-length or reserved CBOR additional info');
  const width = 1 << (info - 24);
  if (state.offset + width > state.bytes.length) throw new CBORError('truncated CBOR head');
  let value = 0n;
  for (let index = 0; index < width; index += 1) {
    value = (value << 8n) | BigIntCtor(state.bytes[state.offset++]);
  }
  if (major !== 7 && value < MIN_WIDTH_VALUE[info - 24]) {
    throw new CBORError('non-minimal CBOR integer encoding');
  }
  return { major, value };
}

function readCBORItem(state, depth) {
  if (state.offset >= state.bytes.length) throw new CBORError('unexpected end of CBOR');
  const first = state.bytes[state.offset];
  if (first >= 0xf4 && first <= 0xf7) {
    state.offset += 1;
    if (first === 0xf4) return false;
    if (first === 0xf5) return true;
    if (first === 0xf6) return null;
    return undefined;
  }
  if (first === 0xf9) {
    if (state.offset + 3 > state.bytes.length) throw new CBORError('truncated float16');
    const bits = (state.bytes[state.offset + 1] << 8) | state.bytes[state.offset + 2];
    state.offset += 3;
    return decodeFloat16(bits);
  }
  if (first === 0xfa) {
    if (state.offset + 5 > state.bytes.length) throw new CBORError('truncated float32');
    const view = new DataViewCtor(state.bytes.buffer, state.bytes.byteOffset + state.offset + 1, 4);
    state.offset += 5;
    return view.getFloat32(0, false);
  }
  if (first === 0xfb) {
    if (state.offset + 9 > state.bytes.length) throw new CBORError('truncated float64');
    const view = new DataViewCtor(state.bytes.buffer, state.bytes.byteOffset + state.offset + 1, 8);
    state.offset += 9;
    return view.getFloat64(0, false);
  }
  const { major, value } = readHead(state);
  if (major === 0) {
    return value <= MAX_SAFE_BIGINT ? Number(value) : value;
  }
  if (major === 1) {
    return value <= MAX_SAFE_BIGINT - 1n ? -1 - Number(value) : -1n - value;
  }
  if (major === 2) {
    if (value > BigIntCtor(state.bytes.length - state.offset)) throw new CBORError('truncated byte string');
    const length = Number(value);
    const slice = u8Slice.call(state.bytes, state.offset, state.offset + length);
    state.offset += length;
    return slice;
  }
  if (major === 3) {
    if (value > BigIntCtor(state.bytes.length - state.offset)) throw new CBORError('truncated text string');
    const length = Number(value);
    const slice = u8Subarray.call(state.bytes, state.offset, state.offset + length);
    state.offset += length;
    try {
      return utf8FatalDecoder.decode(slice);
    } catch {
      throw new CBORError('invalid UTF-8 in text string');
    }
  }
  if (major === 4) {
    if (depth >= CBOR_MAX_DEPTH) throw new CBORError('CBOR nesting exceeds depth limit');
    if (value > BigIntCtor(state.bytes.length - state.offset)) {
      throw new CBORError('array length exceeds remaining bytes');
    }
    const length = Number(value);
    const out = new Array(length);
    for (let index = 0; index < length; index += 1) {
      out[index] = readCBORItem(state, depth + 1);
    }
    return out;
  }
  if (major === 5) {
    if (depth >= CBOR_MAX_DEPTH) throw new CBORError('CBOR nesting exceeds depth limit');
    if (value * 2n > BigIntCtor(state.bytes.length - state.offset)) {
      throw new CBORError('map length exceeds remaining bytes');
    }
    const length = Number(value);
    const out = {};
    const seenKeys = new SetCtor();
    for (let index = 0; index < length; index += 1) {
      if (state.offset >= state.bytes.length || (state.bytes[state.offset] >> 5) !== 3) {
        throw new CBORError('map key must be a UTF-8 text string');
      }
      const key = readCBORItem(state, depth + 1);
      if (setHas.call(seenKeys, key)) throw new CBORError(`duplicate map key: ${key}`);
      setAdd.call(seenKeys, key);
      const itemValue = readCBORItem(state, depth + 1);
      defineProperty(out, key, { value: itemValue, writable: true, enumerable: true, configurable: true });
    }
    return out;
  }
  if (major === 6) {
    if (depth >= CBOR_MAX_DEPTH) throw new CBORError('CBOR nesting exceeds depth limit');
    if (value !== 2n && value !== 3n) throw new CBORError(`unsupported CBOR tag: ${value}`);
    if (state.offset >= state.bytes.length || (state.bytes[state.offset] >> 5) !== 2) {
      throw new CBORError('bignum tag must wrap a byte string');
    }
    const inner = readCBORItem(state, depth + 1);
    if (inner.length > 0 && inner[0] === 0) {
      throw new CBORError('non-minimal bignum magnitude with leading zero byte');
    }
    let magnitude = 0n;
    for (let index = 0; index < inner.length; index += 1) {
      magnitude = (magnitude << 8n) | BigIntCtor(inner[index]);
    }
    return value === 2n ? magnitude : -1n - magnitude;
  }
  throw new CBORError(`unsupported CBOR major type ${major}`);
}

export function decodeCBOR(bytes) {
  if (!(bytes instanceof Uint8ArrayCtor)) throw new TypeErrorCtor('CBOR input must be a Uint8Array');
  const state = { bytes, offset: 0 };
  const value = readCBORItem(state, 0);
  if (state.offset !== bytes.length) throw new CBORError('trailing bytes after CBOR item');
  return value;
}

function validateRequestID(requestID) {
  if (typeof requestID === 'number') {
    if (!isSafeInteger(requestID) || requestID < 1) {
      throw new TypeErrorCtor('requestID must be a positive safe integer');
    }
    return requestID;
  }
  if (typeof requestID === 'bigint') {
    if (requestID < 1n || requestID > 0xffffffffffffffffn) {
      throw new TypeErrorCtor('requestID must be a positive uint64');
    }
    return requestID;
  }
  throw new TypeErrorCtor('requestID must be a positive integer');
}

function normalizeThrownPayload(error) {
  if (error instanceof ErrorCtor) {
    const record = {};
    defineProperty(record, 'name', {
      value: typeof error.name === 'string' && error.name.length > 0 ? error.name : 'Error',
      writable: true,
      enumerable: true,
      configurable: true,
    });
    defineProperty(record, 'message', {
      value: typeof error.message === 'string' ? error.message : '',
      writable: true,
      enumerable: true,
      configurable: true,
    });
    const extraKeys = objectKeys(error);
    for (let index = 0; index < extraKeys.length; index += 1) {
      const key = extraKeys[index];
      if (key === 'name' || key === 'message') continue;
      defineProperty(record, key, {
        value: error[key],
        writable: true,
        enumerable: true,
        configurable: true,
      });
    }
    return record;
  }
  return error;
}

export function encodeReply(requestID, value) {
  return encodeCBOR([FRAME_KIND.REPLY, validateRequestID(requestID), value]);
}

export function encodeThrownReply(requestID, error) {
  return encodeCBOR([FRAME_KIND.THROWN_REPLY, validateRequestID(requestID), normalizeThrownPayload(error)]);
}

export function decodeFrame(bytes) {
  const frame = decodeCBOR(bytes);
  if (!isArray(frame) || frame.length === 0) throw new CBORError('host protocol frame must be a non-empty array');
  const code = frame[0];
  if (code === FRAME_KIND.REQUEST || code === FRAME_KIND.ASYNC_REQUEST) {
    if (frame.length !== 4) throw new CBORError('request frame must have 4 elements');
    const requestID = frame[1];
    const method = frame[2];
    const args = frame[3];
    if ((typeof requestID !== 'number' || !isInteger(requestID) || requestID < 1) && typeof requestID !== 'bigint') {
      throw new CBORError('request frame requestID must be a positive integer');
    }
    if (typeof method !== 'string' || method.length === 0) {
      throw new CBORError('request frame method must be a non-empty string');
    }
    if (!isArray(args)) throw new CBORError('request frame arguments must be an array');
    return {
      kind: code === FRAME_KIND.REQUEST ? 'request' : 'async-request',
      kindCode: code,
      requestID,
      method,
      args,
    };
  }
  if (code === FRAME_KIND.NOTIFICATION) {
    if (frame.length !== 3) throw new CBORError('notification frame must have 3 elements');
    const method = frame[1];
    const args = frame[2];
    if (typeof method !== 'string' || method.length === 0) {
      throw new CBORError('notification frame method must be a non-empty string');
    }
    if (!isArray(args)) throw new CBORError('notification frame arguments must be an array');
    return {
      kind: 'notification',
      kindCode: code,
      requestID: 0,
      method,
      args,
    };
  }
  throw new CBORError(`unexpected engine frame kind: ${String(code)}`);
}

// ---------------------------------------------------------------------------
// Input validation helpers
// ---------------------------------------------------------------------------

function toBytes(input, label) {
  if (typeof input === 'string') return utf8Encoder.encode(input);
  if (input instanceof Uint8ArrayCtor) return input;
  throw new TypeErrorCtor(`${label} must be a string or Uint8Array`);
}

function validateNonNegativeInt(value, label) {
  if (typeof value !== 'number' || !isSafeInteger(value) || value < 0 || value > 0xffffffff) {
    throw new TypeErrorCtor(`${label} must be an integer between 0 and ${0xffffffff}`);
  }
  return value;
}

function validateScopeKey(scopeKey) {
  if (scopeKey === undefined || scopeKey === null) return null;
  if (!(scopeKey instanceof Uint8ArrayCtor) || scopeKey.length !== SCOPE_KEY_BYTES) {
    throw new TypeErrorCtor(`scopeKey must be a ${SCOPE_KEY_BYTES}-byte Uint8Array`);
  }
  return scopeKey;
}

function validateTimeZone(timeZone) {
  if (timeZone === undefined || timeZone === null) return null;
  if (typeof timeZone !== 'object') throw new TypeErrorCtor('timeZone must be an object');
  const initialOffset = timeZone.initialOffset;
  if (typeof initialOffset !== 'number' || !isInteger(initialOffset)) {
    throw new TypeErrorCtor('timeZone.initialOffset must be an integer millisecond offset');
  }
  const transitions = timeZone.transitions ?? [];
  if (!isArray(transitions)) throw new TypeErrorCtor('timeZone.transitions must be an array');
  const normalized = [];
  for (let index = 0; index < transitions.length; index += 1) {
    const entry = transitions[index];
    if (!entry || typeof entry !== 'object') {
      throw new TypeErrorCtor('timeZone.transitions entries must be objects');
    }
    const instant = typeof entry.instant === 'bigint' ? entry.instant : BigIntCtor(entry.instant);
    if (typeof entry.offset !== 'number' || !isInteger(entry.offset)) {
      throw new TypeErrorCtor('timeZone transition offset must be an integer');
    }
    arrayPush.call(normalized, { instant, offset: entry.offset | 0 });
  }
  return { initialOffset: initialOffset | 0, transitions: normalized };
}

function validateFuel(fuel) {
  if (typeof fuel === 'bigint') {
    if (fuel < 0n || fuel > 0xffffffffffffffffn) {
      throw new TypeErrorCtor('fuel must be a non-negative uint64');
    }
    return fuel;
  }
  if (typeof fuel !== 'number' || !isSafeInteger(fuel) || fuel < 0) {
    throw new TypeErrorCtor('fuel must be a non-negative safe integer or bigint');
  }
  return BigIntCtor(fuel);
}

function decodeBigIntMagnitude(bytes, negative) {
  let magnitude = 0n;
  for (let index = 0; index < bytes.length; index += 1) {
    magnitude = (magnitude << 8n) | BigIntCtor(bytes[index]);
  }
  return negative ? -1n - magnitude : magnitude;
}

const INTERNAL = Symbol('tinyscript.internal');

// ---------------------------------------------------------------------------
// Tinyscript instance (shared across native Node-API and WebAssembly drivers)
// ---------------------------------------------------------------------------

export function createTinyscript(driver) {
  return new Tinyscript(INTERNAL, driver);
}

export class Tinyscript {
  #driver;

  constructor(token, driver) {
    if (token !== INTERNAL || !driver) {
      throw new TypeErrorCtor('Tinyscript must be constructed through load(), loadRuntime(), open(), or openRuntime()');
    }
    this.#driver = driver;
    this.backend = driver.backend;
    this.version = driver.version;
    this.hostProtocolVersion = driver.hostProtocolVersion;
    this.hasCompiler = driver.hasCompiler;
  }

  get _driver() {
    return this.#driver;
  }

  #compileRaw(source, options, target) {
    if (typeof source !== 'string') throw new TypeErrorCtor('source must be a string');
    if (!this.hasCompiler) {
      throw new TinyscriptError({
        kind: 'unsupported',
        status: 'unsupported',
        reason: 'compiler is not included in the runtime-only instance; compile ahead of time or use load()/open()',
      });
    }
    const opts = options ?? {};
    const filename =
      opts.filename !== undefined
        ? String(opts.filename)
        : opts.typescript
          ? 'main.ts'
          : 'main.js';
    const debug = opts.debug === undefined ? true : Boolean(opts.debug);

    const sources = [{ name: utf8Encoder.encode(filename), text: utf8Encoder.encode(source) }];
    const files = [];
    if (opts.files !== undefined && opts.files !== null) {
      if (typeof opts.files !== 'object') throw new TypeErrorCtor('files must be a record of filename to source');
      const fileNames = objectKeys(opts.files);
      for (let index = 0; index < fileNames.length; index += 1) {
        const name = fileNames[index];
        arrayPush.call(files, {
          name: utf8Encoder.encode(name),
          text: toBytes(opts.files[name], `files[${name}]`),
        });
      }
    }

    const scripts = [];
    if (opts.script) {
      const exportName = typeof opts.script === 'string' ? opts.script : 'main';
      arrayPush.call(scripts, {
        source: 0,
        exportName: utf8Encoder.encode(exportName),
        declareName: null,
      });
    }

    return this.#driver.compile({
      sources,
      files,
      scripts,
      entrySource: 0,
      target,
      debug: debug ? 1 : 0,
    });
  }

  compileToBytes(source, options) {
    return this.#compileRaw(source, options, TARGET_BYTECODE);
  }

  compileToWASM(source, options) {
    return this.#compileRaw(source, options, TARGET_WASM);
  }

  compile(source, options) {
    const image = this.#compileRaw(source, options, TARGET_BYTECODE);
    return this.loadImage(image);
  }

  loadImage(image) {
    if (!(image instanceof Uint8ArrayCtor) || image.length === 0) {
      throw new TypeErrorCtor('image must be a non-empty Uint8Array');
    }
    const imageCopy = u8Slice.call(image, 0);
    const handle = this.#driver.programOpen(imageCopy);
    return new Program(INTERNAL, this, handle, imageCopy);
  }

  openEngine(options) {
    const opts = options ?? {};
    const workspaceBytes =
      opts.workspaceBytes !== undefined ? validateNonNegativeInt(opts.workspaceBytes, 'workspaceBytes') : 0;
    const compileCacheBytes =
      opts.compileCacheBytes !== undefined
        ? validateNonNegativeInt(opts.compileCacheBytes, 'compileCacheBytes')
        : this.hasCompiler
          ? 2 * 1024 * 1024
          : 0;
    const maxCallDepth =
      opts.maxCallDepth !== undefined ? validateNonNegativeInt(opts.maxCallDepth, 'maxCallDepth') : 0;
    const hostPacketBytes =
      opts.hostPacketBytes !== undefined ? validateNonNegativeInt(opts.hostPacketBytes, 'hostPacketBytes') : 0;
    const hostScratchBytes =
      opts.hostScratchBytes !== undefined ? validateNonNegativeInt(opts.hostScratchBytes, 'hostScratchBytes') : 0;
    let hostHooks = 0;
    if (opts.hostHooks !== undefined && opts.hostHooks !== null) {
      if (typeof opts.hostHooks !== 'object') throw new TypeErrorCtor('hostHooks must be an object');
      if (opts.hostHooks.promiseRejection) hostHooks |= HOOK_PROMISE_REJECTION;
      if (opts.hostHooks.compileStrings) hostHooks |= HOOK_COMPILE_STRINGS;
    }

    const handle = this.#driver.engineOpen({
      workspaceBytes,
      compileCacheBytes,
      maxCallDepth,
      hostPacketBytes,
      hostScratchBytes,
      hostHooks,
    });
    return new Engine(INTERNAL, this, handle);
  }
}

// ---------------------------------------------------------------------------
// Program
// ---------------------------------------------------------------------------

export class Program {
  #ts;
  #handle;
  #image;
  #sessions = new SetCtor();
  #closed = false;

  constructor(token, ts, handle, image) {
    if (token !== INTERNAL) throw new TypeErrorCtor('Program must be constructed through Tinyscript.compile() or loadImage()');
    this.#ts = ts;
    this.#handle = handle;
    this.#image = image;
  }

  get _ts() {
    return this.#ts;
  }

  get _handle() {
    if (this.#closed) throw new TypeErrorCtor('program is closed');
    return this.#handle;
  }

  get closed() {
    return this.#closed;
  }

  get image() {
    if (this.#closed) throw new TypeErrorCtor('program is closed');
    return u8Slice.call(this.#image, 0);
  }

  _attachSession(session) {
    setAdd.call(this.#sessions, session);
  }

  _detachSession(session) {
    setDelete.call(this.#sessions, session);
  }

  disassemble() {
    if (this.#closed) throw new TypeErrorCtor('program is closed');
    return this.#ts._driver.programDisassemble(this.#handle);
  }

  close() {
    if (this.#closed) return;
    if (this.#sessions.size > 0) {
      throw new TypeErrorCtor('cannot close program while sessions opened from it are still open');
    }
    this.#ts._driver.programClose(this.#handle);
    this.#closed = true;
    this.#handle = null;
  }
}

if (disposeSymbol !== null) {
  defineProperty(Program.prototype, disposeSymbol, {
    value() {
      this.close();
    },
    writable: true,
    configurable: true,
  });
}

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------

export class Engine {
  #ts;
  #handle;
  #sessions = new SetCtor();
  #closed = false;

  constructor(token, ts, handle) {
    if (token !== INTERNAL) throw new TypeErrorCtor('Engine must be constructed through Tinyscript.openEngine()');
    this.#ts = ts;
    this.#handle = handle;
  }

  get closed() {
    return this.#closed;
  }

  _detachSession(session) {
    setDelete.call(this.#sessions, session);
  }

  openSession(program, options) {
    if (this.#closed) throw new TypeErrorCtor('engine is closed');
    if (!(program instanceof Program)) throw new TypeErrorCtor('program must be a Program instance');
    if (program._ts !== this.#ts) {
      throw new TypeErrorCtor('program belongs to a different Tinyscript instance');
    }
    const programHandle = program._handle;
    const opts = options ?? {};
    const maxHeapBytes =
      opts.maxHeapBytes !== undefined ? validateNonNegativeInt(opts.maxHeapBytes, 'maxHeapBytes') : 0;
    const input =
      opts.input !== undefined && opts.input !== null ? toBytes(opts.input, 'input') : null;
    let cliArguments = null;
    if (opts.cliArguments !== undefined && opts.cliArguments !== null) {
      if (!isArray(opts.cliArguments)) throw new TypeErrorCtor('cliArguments must be an array');
      cliArguments = [];
      for (let index = 0; index < opts.cliArguments.length; index += 1) {
        arrayPush.call(cliArguments, toBytes(opts.cliArguments[index], `cliArguments[${index}]`));
      }
    }
    const timeZone = validateTimeZone(opts.timeZone);

    const sessionHandle = this.#ts._driver.sessionOpen(this.#handle, programHandle, {
      maxHeapBytes,
      input,
      cliArguments,
      timeZone,
    });
    const session = new Session(INTERNAL, this.#ts, this, program, sessionHandle);
    setAdd.call(this.#sessions, session);
    program._attachSession(session);
    return session;
  }

  reload(program, offload, options) {
    if (this.#closed) throw new TypeErrorCtor('engine is closed');
    if (!(program instanceof Program)) throw new TypeErrorCtor('program must be a Program instance');
    if (program._ts !== this.#ts) {
      throw new TypeErrorCtor('program belongs to a different Tinyscript instance');
    }
    if (!(offload instanceof Uint8ArrayCtor) || offload.length === 0) {
      throw new TypeErrorCtor('offload must be a non-empty Uint8Array');
    }
    const programHandle = program._handle;
    const opts = options ?? {};
    const maxHeapBytes =
      opts.maxHeapBytes !== undefined ? validateNonNegativeInt(opts.maxHeapBytes, 'maxHeapBytes') : 0;
    const scopeKey = validateScopeKey(opts.scopeKey);
    const timeZone = validateTimeZone(opts.timeZone);

    const sessionHandle = this.#ts._driver.sessionReload(this.#handle, programHandle, {
      image: offload,
      maxHeapBytes,
      scopeKey,
      timeZone,
    });
    const session = new Session(INTERNAL, this.#ts, this, program, sessionHandle);
    setAdd.call(this.#sessions, session);
    program._attachSession(session);
    return session;
  }

  close() {
    if (this.#closed) return;
    if (this.#sessions.size > 0) {
      throw new TypeErrorCtor('cannot close engine while sessions on it are still open');
    }
    this.#ts._driver.engineClose(this.#handle);
    this.#closed = true;
    this.#handle = null;
  }
}

if (disposeSymbol !== null) {
  defineProperty(Engine.prototype, disposeSymbol, {
    value() {
      this.close();
    },
    writable: true,
    configurable: true,
  });
}

// ---------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------

export class Session {
  #ts;
  #engine;
  #program;
  #handle;
  #closed = false;

  constructor(token, ts, engine, program, handle) {
    if (token !== INTERNAL) throw new TypeErrorCtor('Session must be constructed through Engine.openSession() or reload()');
    this.#ts = ts;
    this.#engine = engine;
    this.#program = program;
    this.#handle = handle;
  }

  get closed() {
    return this.#closed;
  }

  #assertOpen() {
    if (this.#closed) throw new TypeErrorCtor('session is closed');
  }

  call(name = '', args) {
    this.#assertOpen();
    if (typeof name !== 'string') throw new TypeErrorCtor('export name must be a string');
    const nameBytes = utf8Encoder.encode(name);
    let argumentCount = 0;
    let cborBytes = new Uint8ArrayCtor(0);
    if (args !== undefined) {
      if (!isArray(args)) throw new TypeErrorCtor('args must be an array');
      argumentCount = args.length;
      if (argumentCount > 0) cborBytes = encodeCBOR(args);
    }
    this.#ts._driver.sessionCall(this.#handle, {
      name: nameBytes,
      argumentCount,
      cborArgs: cborBytes,
      exportName: name,
    });
  }

  run(fuel) {
    this.#assertOpen();
    const fuelValue = validateFuel(fuel);
    const { statusCode, instructions, requestID, rawBytes } = this.#ts._driver.sessionRun(this.#handle, fuelValue);
    const status = statusName(statusCode);
    let frameBytes = null;
    let frame = null;
    let reason = null;
    if (statusCode === STATUS_CODE.EFFECT || statusCode === STATUS_CODE.NOTIFY) {
      frameBytes = rawBytes;
      if (rawBytes !== null && rawBytes.length > 0) {
        frame = decodeFrame(rawBytes);
      }
    } else if (statusCode === STATUS_CODE.UNSUPPORTED) {
      reason = rawBytes !== null ? utf8Decoder.decode(rawBytes) : 'unsupported feature';
    }
    return {
      status,
      instructions,
      requestID,
      frameBytes,
      frame,
      reason,
    };
  }

  replyFrame(frame) {
    this.#assertOpen();
    if (!(frame instanceof Uint8ArrayCtor)) throw new TypeErrorCtor('frame must be a Uint8Array');
    this.#ts._driver.sessionReply(this.#handle, frame);
  }

  reply(requestID, value) {
    this.replyFrame(encodeReply(requestID, value));
  }

  replyThrow(requestID, error) {
    this.replyFrame(encodeThrownReply(requestID, error));
  }

  resume(requestID, options) {
    this.#assertOpen();
    const id = BigIntCtor(validateRequestID(requestID));
    const opts = options ?? {};
    const kindName = opts.kind ?? 'next';
    const kindCode = RESUME_KIND[kindName];
    if (kindCode === undefined) {
      throw new TypeErrorCtor("resume kind must be 'next', 'return', or 'throw'");
    }
    const hasValue = 'value' in opts && opts.value !== undefined;
    const cborBytes = hasValue ? encodeCBOR(opts.value) : null;
    this.#ts._driver.sessionResume(this.#handle, {
      kindCode,
      requestID: id,
      cborBytes,
    });
  }

  cancel() {
    this.#assertOpen();
    this.#ts._driver.sessionCancel(this.#handle);
  }

  runJobs() {
    this.#assertOpen();
    return this.#ts._driver.sessionRunJobs(this.#handle);
  }

  endJob() {
    this.#assertOpen();
    this.#ts._driver.sessionEndJob(this.#handle);
  }

  collect() {
    this.#assertOpen();
    return this.#ts._driver.sessionCollect(this.#handle);
  }

  readResultCBOR() {
    this.#assertOpen();
    return this.#ts._driver.sessionReadResultCBOR(this.#handle);
  }

  readResult() {
    return decodeCBOR(this.readResultCBOR());
  }

  readException() {
    this.#assertOpen();
    return this.#ts._driver.sessionReadException(this.#handle);
  }

  readSettled() {
    this.#assertOpen();
    const settled = this.#ts._driver.sessionReadSettled(this.#handle);
    const state = PROMISE_STATES[settled.stateCode] ?? 'pending';
    const reasonName = settled.reasonName ?? '';
    const reasonMessage = settled.reasonMessage ?? '';
    let value;
    if (settled.statusCode === STATUS_CODE.OK && state !== 'pending') {
      const kind = settled.kind;
      if (kind === 0) value = undefined;
      else if (kind === 1) value = settled.number;
      else if (kind === 2) value = settled.number !== 0;
      else if (kind === 3) value = null;
      else if (kind === 4) value = settled.text ?? '';
      else if (kind === 5 || kind === 6) {
        value = decodeBigIntMagnitude(settled.bytes ?? new Uint8ArrayCtor(0), kind === 6);
      }
    } else if (settled.statusCode === STATUS_CODE.UNSUPPORTED && state === 'fulfilled') {
      value = this.readResult();
    }
    if (state === 'pending') return { state };
    if (state === 'fulfilled') return { state, value };
    return { state, value, reasonName, reasonMessage };
  }

  offload(options) {
    this.#assertOpen();
    const opts = options ?? {};
    const scopeKey = validateScopeKey(opts.scopeKey);
    const flags = opts.collect === false ? OFFLOAD_NO_COLLECT : OFFLOAD_DEFAULT;
    return this.#ts._driver.sessionOffload(this.#handle, { flags, scopeKey });
  }

  async drive(options) {
    this.#assertOpen();
    const opts = options ?? {};
    const totalFuel = opts.fuel !== undefined ? opts.fuel : 10_000_000;
    if (typeof totalFuel !== 'number' || !isFiniteNumber(totalFuel) || totalFuel <= 0) {
      throw new TypeErrorCtor('fuel must be a positive number');
    }
    const sliceFuel = opts.sliceFuel !== undefined ? opts.sliceFuel : 0;
    if (sliceFuel !== 0 && (typeof sliceFuel !== 'number' || !isFiniteNumber(sliceFuel) || sliceFuel <= 0)) {
      throw new TypeErrorCtor('sliceFuel must be a positive number');
    }

    let remaining = totalFuel;
    let totalInstructions = 0;
    const pending = new MapCtor();
    const ready = [];
    let wakeWaiter = null;

    const enqueue = (item) => {
      arrayPush.call(ready, item);
      if (wakeWaiter !== null) {
        const wake = wakeWaiter;
        wakeWaiter = null;
        wake();
      }
    };

    const waitForReady = () => {
      if (ready.length > 0) return PromiseCtor.resolve();
      return new PromiseCtor((resolve) => {
        wakeWaiter = resolve;
      });
    };

    const flushReady = () => {
      let delivered = false;
      while (ready.length > 0) {
        const item = ready.shift();
        if (!pending.has(item.id)) continue;
        mapDelete.call(pending, item.id);
        if (item.ok) this.reply(item.id, item.value);
        else this.replyThrow(item.id, item.error);
        delivered = true;
      }
      return delivered;
    };

    const cancelAllTimers = () => {
      if (!opts.timers || typeof opts.timers.cancel !== 'function') return;
      for (const entry of mapValues.call(pending)) {
        if (entry.type === 'timer' && entry.handle !== undefined) {
          opts.timers.cancel(entry.handle);
        }
      }
      pending.clear();
    };

    try {
      for (;;) {
        const budget =
          sliceFuel > 0
            ? Math.min(sliceFuel, Math.max(1, Math.floor(remaining)))
            : Math.max(1, Math.floor(remaining));
        const step = this.run(budget);
        const spent =
          step.status === 'yield'
            ? step.instructions > 0
              ? step.instructions
              : budget
            : step.instructions < budget
              ? step.instructions
              : 1;
        totalInstructions += spent;
        remaining -= spent;

        if (step.status === 'yield') {
          flushReady();
          if (remaining <= 0) {
            throw new TinyscriptError({
              kind: 'limit',
              status: 'limit',
              reason: `fuel budget exhausted after ${totalInstructions} instructions`,
            });
          }
          if (typeof opts.onYield === 'function') {
            await opts.onYield(totalInstructions);
          } else if (sliceFuel > 0) {
            await new PromiseCtor((resolve) => {
              if (typeof setTimeout === 'function') setTimeout(resolve, 0);
              else resolve();
            });
          }
          continue;
        }

        if (step.status === 'effect') {
          const { requestID, method, args } = step.frame;
          if (method === 'clock.now') {
            if (typeof opts.clock !== 'function') {
              throw new TinyscriptError({
                kind: 'unsupported',
                status: 'unsupported',
                reason: 'guest requested clock.now but no clock hook was provided',
              });
            }
            this.reply(requestID, opts.clock());
          } else if (method === 'random.next') {
            if (typeof opts.random !== 'function') {
              throw new TinyscriptError({
                kind: 'unsupported',
                status: 'unsupported',
                reason: 'guest requested random.next but no random hook was provided',
              });
            }
            this.reply(requestID, opts.random());
          } else if (method === 'compiler.allow') {
            try {
              const allowed =
                typeof opts.onCompileAllow === 'function'
                  ? opts.onCompileAllow(args[0], args[1], args[2], args[3])
                  : typeof opts.onRequest === 'function'
                    ? opts.onRequest(method, args, requestID)
                    : false;
              this.reply(requestID, allowed);
            } catch (error) {
              this.replyThrow(requestID, error);
            }
          } else if (typeof opts.onRequest === 'function') {
            try {
              const answer = opts.onRequest(method, args, requestID);
              this.reply(requestID, answer);
            } catch (error) {
              this.replyThrow(requestID, error);
            }
          } else {
            this.replyThrow(requestID, new ErrorCtor(`unhandled host request: ${method}`));
          }
          continue;
        }

        if (step.status === 'notify') {
          const { kind, requestID, method, args } = step.frame;
          if (kind === 'async-request') {
            if (method === 'timer.set') {
              if (!opts.timers || typeof opts.timers.set !== 'function') {
                throw new TinyscriptError({
                  kind: 'unsupported',
                  status: 'unsupported',
                  reason: 'guest requested timer.set but no timers hook was provided',
                });
              }
              const entry = { type: 'timer', handle: undefined };
              mapSet.call(pending, requestID, entry);
              entry.handle = opts.timers.set(args[0], () => {
                if (pending.has(requestID)) enqueue({ id: requestID, ok: true, value: undefined });
              });
            } else if (typeof opts.onAsyncRequest === 'function') {
              mapSet.call(pending, requestID, { type: 'async' });
              PromiseCtor.resolve()
                .then(() => opts.onAsyncRequest(method, args, requestID))
                .then(
                  (value) => enqueue({ id: requestID, ok: true, value }),
                  (error) => enqueue({ id: requestID, ok: false, error }),
                );
            } else {
              mapSet.call(pending, requestID, { type: 'async' });
              enqueue({ id: requestID, ok: false, error: new ErrorCtor(`unhandled async host request: ${method}`) });
            }
          } else {
            if (method === 'timer.cancel') {
              const cancelledID = args[0];
              const entry = mapGet.call(pending, cancelledID);
              if (entry !== undefined) {
                mapDelete.call(pending, cancelledID);
                if (entry.type === 'timer' && opts.timers && typeof opts.timers.cancel === 'function') {
                  opts.timers.cancel(entry.handle);
                }
              }
            }
            if (method === 'console.write' && typeof opts.console === 'function') {
              const raw = args[0];
              const text = raw instanceof Uint8ArrayCtor ? utf8Decoder.decode(raw) : String(raw);
              opts.console(text, raw);
            }
            if (method === 'promise.rejection' && typeof opts.onPromiseRejection === 'function') {
              opts.onPromiseRejection(args[0]);
            }
            if (typeof opts.onNotify === 'function') {
              opts.onNotify(method, args);
            }
          }
          continue;
        }

        if (step.status === 'waiting') {
          if (pending.size === 0 && ready.length === 0) {
            throw new TinyscriptError({
              kind: 'invalid',
              status: 'invalid',
              reason: 'session is waiting with no pending async requests',
            });
          }
          await waitForReady();
          flushReady();
          continue;
        }

        if (step.status === 'done') {
          flushReady();
          if (this.runJobs()) continue;

          let settled = null;
          try {
            settled = this.readSettled();
          } catch {
            settled = null;
          }

          if (settled !== null) {
            if (settled.state === 'pending') {
              if (pending.size === 0 && ready.length === 0) {
                throw new TinyscriptError({
                  kind: 'invalid',
                  status: 'invalid',
                  reason: 'returned promise remained pending with no pending async requests',
                });
              }
              await waitForReady();
              flushReady();
              if (this.runJobs()) continue;
              continue;
            }
            if (settled.state === 'rejected') {
              this.endJob();
              const label = settled.reasonName
                ? `${settled.reasonName}${settled.reasonMessage ? `: ${settled.reasonMessage}` : ''}`
                : settled.value !== undefined
                  ? String(settled.value)
                  : 'unhandled promise rejection';
              throw new TinyscriptError({
                kind: 'thrown',
                status: 'thrown',
                reason: label,
                exception: {
                  name: settled.reasonName,
                  message: settled.reasonMessage,
                  file: '',
                  line: 0,
                  column: 0,
                },
                value: settled.value,
              });
            }
            this.endJob();
            return settled.value;
          }

          if (pending.size > 0 && opts.drainTimers !== false) {
            await waitForReady();
            flushReady();
            if (this.runJobs()) continue;
            continue;
          }

          const result = this.readResult();
          this.endJob();
          return result;
        }

        if (step.status === 'thrown') {
          const exception = this.readException();
          let thrownValue;
          try {
            thrownValue = this.readResult();
          } catch {
            thrownValue = undefined;
          }
          this.endJob();
          const reason = exception.name
            ? `${exception.name}${exception.message ? `: ${exception.message}` : ''}`
            : thrownValue !== undefined
              ? String(thrownValue)
              : 'uncaught exception';
          throw new TinyscriptError({
            kind: 'thrown',
            status: 'thrown',
            reason,
            source: exception.file,
            line: exception.line,
            column: exception.column,
            exception,
            value: thrownValue,
          });
        }

        if (step.status === 'suspended') {
          throw new TinyscriptError({
            kind: 'unsupported',
            status: 'unsupported',
            reason: 'session suspended at generator yield; step generators explicitly with run() and resume()',
          });
        }

        throw new TinyscriptError({
          kind: step.status,
          status: step.status,
          reason: step.reason ?? `execution stopped with ${step.status}`,
        });
      }
    } catch (error) {
      cancelAllTimers();
      throw error;
    }
  }

  close() {
    if (this.#closed) return;
    this.#ts._driver.sessionClose(this.#handle);
    this.#closed = true;
    this.#handle = null;
    this.#engine._detachSession(this);
    this.#program._detachSession(this);
  }
}

if (disposeSymbol !== null) {
  defineProperty(Session.prototype, disposeSymbol, {
    value() {
      this.close();
    },
    writable: true,
    configurable: true,
  });
}
