// A tinyscript image, byte by byte: the WebAssembly module's sections, and
// in each one the fields tinyscript's src/emit.c writes, each with the
// bytes it spans, so a page can draw the bytes and say what every one is.
// No dependencies: page.mjs runs it in the browser, main.mjs in Node.js.
//
// decode(bytes) returns { size, bytes, sections, ctx }, a section being { name, id,
// start, end, fields, rows, columns }: fields are { start, end, label,
// value } in byte order, rows a table of what the section says, in terms
// of the rest of the image (a function index becomes its name).

const TEXT = new TextDecoder('utf-8', { fatal: false });

export const STANDARD = { 1: 'type', 2: 'import', 3: 'function', 4: 'table', 5: 'memory', 6: 'global', 7: 'export', 8: 'start', 9: 'element', 10: 'code', 11: 'data', 12: 'datacount', 13: 'tag' };

// WebAssembly's value types, which carry values across a call.
const WASM_TYPES = { 0x7f: 'i32', 0x7e: 'i64', 0x7d: 'f32', 0x7c: 'f64', 0x70: 'funcref', 0x6f: 'externref', 0x40: 'void' };

// tinyscript's source types (src/internal.h): what a carrier holds. An
// export's records in tinyscript.abi give one per parameter and result.
const SOURCE_TYPES = {
  0x7c: 'number', 0x7d: 'f32', 0x7e: 'i64', 0x7f: 'boolean', 0x40: 'void',
  1: 'bigint', 2: 'null', 3: 'string', 4: 'Set', 5: 'any value', 6: 'Map', 7: 'Array', 8: 'iterator',
  9: 'iterator result', 10: 'symbol', 11: 'object', 12: 'built-in function', 14: 'function',
  15: 'WeakMap', 16: 'WeakSet', 17: 'WeakRef',
};

// What kind of callable a guest function is (TA_JS_* in src/internal.h).
const CALLABLES = { 1: 'function or method', 2: 'generator', 3: 'async function', 4: 'async generator', 5: 'constructor function', 6: 'class', 7: 'derived class' };

const EXTERNAL = { 0: 'function', 1: 'table', 2: 'memory', 3: 'global', 4: 'tag' };

export const hex = (n, width = 2) => n.toString(16).padStart(width, '0');
const typeName = (code) => WASM_TYPES[code] ?? `0x${hex(code)}`;
const sourceName = (code) => SOURCE_TYPES[code] ?? `type ${code}`;

class Reader {
  constructor(bytes, start, end, fields) {
    this.bytes = bytes; this.at = start; this.end = end; this.fields = fields;
  }
  get done() { return this.at >= this.end; }
  mark(start, label, value) {
    this.fields.push({ start, end: this.at, label, value });
    return value;
  }
  raw() {
    if (this.at >= this.end) throw new RangeError(`read past the end at ${this.at}`);
    return this.bytes[this.at++];
  }
  rawU() {
    let result = 0, shift = 0, byte;
    do { byte = this.raw(); result += (byte & 0x7f) * 2 ** shift; shift += 7; } while (byte & 0x80);
    return result;
  }
  rawS(bits = 32) {
    let result = 0n, shift = 0n, byte;
    do { byte = this.raw(); result |= BigInt(byte & 0x7f) << shift; shift += 7n; } while (byte & 0x80);
    if (byte & 0x40) result -= 1n << shift;
    return bits === 32 ? Number(BigInt.asIntN(32, result)) : BigInt.asIntN(64, result);
  }
  byte(label, show = (v) => v) { const start = this.at; const value = this.raw(); this.mark(start, label, show(value)); return value; }
  u(label, show = (v) => v) { const start = this.at; const value = this.rawU(); this.mark(start, label, show(value)); return value; }
  s(label, bits) { const start = this.at; return this.mark(start, label, this.rawS(bits)); }
  name(label) {
    const start = this.at;
    const length = this.rawU();
    const text = TEXT.decode(this.bytes.subarray(this.at, this.at + length));
    this.at += length;
    this.mark(start, label, JSON.stringify(text));
    return text;
  }
  skip(length, label, value = `${length} bytes`) {
    const start = this.at;
    this.at += length;
    if (this.at > this.end) throw new RangeError(`${label}: past the end`);
    this.mark(start, label, value);
    return this.bytes.subarray(start, this.at);
  }
  rest(label) { return this.at < this.end ? this.skip(this.end - this.at, label) : this.bytes.subarray(this.at, this.at); }
  // A constant expression: an instruction, its immediate and end.
  expression(label) {
    const start = this.at;
    const op = this.raw();
    let value;
    if (op === 0x41) value = this.rawS(32);
    else if (op === 0x42) value = this.rawS(64);
    else if (op === 0x43) { value = new DataView(this.bytes.buffer, this.bytes.byteOffset + this.at, 4).getFloat32(0, true); this.at += 4; }
    else if (op === 0x44) { value = new DataView(this.bytes.buffer, this.bytes.byteOffset + this.at, 8).getFloat64(0, true); this.at += 8; }
    else if (op === 0x23 || op === 0xd2) value = this.rawU();
    const kind = { 0x41: 'i32.const', 0x42: 'i64.const', 0x43: 'f32.const', 0x44: 'f64.const', 0x23: 'global.get', 0xd2: 'ref.func' }[op] ?? `op 0x${hex(op)}`;
    if (this.raw() !== 0x0b) throw new RangeError(`${label}: no end`);
    return this.mark(start, label, `${kind} ${value}`);
  }
}

// The sections, located: id, size and where each one's bytes are.
function split(bytes) {
  const magic = [0, 0x61, 0x73, 0x6d];
  if (bytes.length < 8 || magic.some((b, i) => bytes[i] !== b)) throw new Error('not a WebAssembly module: no \\0asm');
  const located = [];
  let at = 8;
  while (at < bytes.length) {
    const reader = new Reader(bytes, at, bytes.length, []);
    const id = reader.raw();
    const size = reader.rawU();
    const body = reader.at;
    let name = STANDARD[id] ?? `section ${id}`;
    if (id === 0) {
      const inner = new Reader(bytes, body, body + size, []);
      const length = inner.rawU();
      name = TEXT.decode(bytes.subarray(inner.at, inner.at + length));
    }
    located.push({ id, name, start: at, body, end: body + size });
    at = body + size;
  }
  if (at !== bytes.length) throw new Error('the last section runs past the end of the image');
  return located;
}

// What the custom sections need to know of the standard ones, read first:
// the signatures, imports, functions, exports, table slots, data, names.
function context(bytes, located) {
  const ctx = { types: [], imports: [], functionTypes: [], exports: [], slots: new Map(), data: null, dataAt: 0, names: new Map(), globals: 0 };
  for (const section of located) {
    const r = new Reader(bytes, section.body, section.end, []);
    if (section.id === 1) {
      for (let n = r.rawU(); n > 0; n--) {
        r.raw();
        const params = Array.from({ length: r.rawU() }, () => r.raw());
        const results = Array.from({ length: r.rawU() }, () => r.raw());
        ctx.types.push({ params, results });
      }
    } else if (section.id === 2) {
      for (let n = r.rawU(); n > 0; n--) {
        const moduleLength = r.rawU();
        const module = TEXT.decode(bytes.subarray(r.at, r.at + moduleLength)); r.at += moduleLength;
        const fieldLength = r.rawU();
        const field = TEXT.decode(bytes.subarray(r.at, r.at + fieldLength)); r.at += fieldLength;
        const kind = r.raw();
        if (kind === 0) { ctx.imports.push(`${module}.${field}`); ctx.functionTypes.push(r.rawU()); }
        else if (kind === 4) { r.raw(); r.rawU(); }
        else if (kind === 3) { r.raw(); r.raw(); ctx.globals++; }
        else if (kind === 2) { const flags = r.rawU(); r.rawU(); if (flags & 1) r.rawU(); }
        else if (kind === 1) { r.raw(); const flags = r.rawU(); r.rawU(); if (flags & 1) r.rawU(); }
      }
    } else if (section.id === 3) {
      for (let n = r.rawU(); n > 0; n--) ctx.functionTypes.push(r.rawU());
    } else if (section.id === 7) {
      for (let n = r.rawU(); n > 0; n--) {
        const length = r.rawU();
        const name = TEXT.decode(bytes.subarray(r.at, r.at + length)); r.at += length;
        const kind = r.raw();
        ctx.exports.push({ name, kind, index: r.rawU() });
      }
    } else if (section.id === 9) {
      for (let n = r.rawU(); n > 0; n--) {
        if (r.rawU() !== 0) break;
        r.raw(); const slot = r.rawS(32); r.raw();
        for (let count = r.rawU(), i = 0; i < count; i++) ctx.slots.set(slot + i, r.rawU());
      }
    } else if (section.id === 11) {
      if (r.rawU() > 0 && r.rawU() === 0) {
        r.raw(); ctx.dataAt = r.rawS(32); r.raw();
        const length = r.rawU();
        ctx.data = bytes.subarray(r.at, r.at + length);
      }
    } else if (section.id === 0 && section.name === 'name') {
      const length = r.rawU();
      r.at += length;
      while (!r.done) {
        const sub = r.raw(), size = r.rawU(), end = r.at + size;
        if (sub === 1) {
          for (let n = r.rawU(); n > 0; n--) {
            const index = r.rawU(), l = r.rawU();
            ctx.names.set(index, TEXT.decode(bytes.subarray(r.at, r.at + l))); r.at += l;
          }
        }
        r.at = end;
      }
    }
  }
  return ctx;
}

// A function by its index: its name, from the name section or the import.
export function functionName(ctx, index) {
  if (index < ctx.imports.length) return ctx.imports[index];
  return ctx.names.get(index) || ctx.exports.find((e) => e.kind === 0 && e.index === index)?.name || `function ${index}`;
}

function signature(ctx, index) {
  const type = ctx.types[ctx.functionTypes[index]];
  return type ? `(${type.params.map(typeName).join(', ')}) → ${type.results.length ? type.results.map(typeName).join(', ') : 'void'}` : '?';
}

// A string of the image's data: four bytes of length in UTF-16 code
// units, then the units, as src/prepare.c reads a function's name.
function dataString(ctx, address) {
  const at = address - ctx.dataAt;
  if (!ctx.data || at < 0 || at + 4 > ctx.data.length) return `@${address}`;
  const view = new DataView(ctx.data.buffer, ctx.data.byteOffset + at);
  const units = view.getUint32(0, true);
  if (at + 4 + 2 * units > ctx.data.length) return `@${address}`;
  let text = '';
  for (let i = 0; i < units; i++) text += String.fromCharCode(view.getUint16(4 + 2 * i, true));
  return JSON.stringify(text);
}

const fn = (ctx) => (v) => `${v}: ${functionName(ctx, v)}`;
const fnPlusOne = (ctx) => (v) => `${v} − 1 = ${v - 1}: ${functionName(ctx, v - 1)}`;

// Each section's decoder: it reads the body after the id, size (and a
// custom section's name), records fields, and returns { columns, rows }.
const DECODERS = {
  type(r) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      r.byte(`type ${i}: form`, (v) => (v === 0x60 ? 'func' : `0x${hex(v)}`));
      const params = Array.from({ length: r.u(`type ${i}: parameters`) }, (_, k) => r.byte(`type ${i}: parameter ${k}`, typeName));
      const results = Array.from({ length: r.u(`type ${i}: results`) }, (_, k) => r.byte(`type ${i}: result ${k}`, typeName));
      rows.push([i, `(${params.map(typeName).join(', ')})`, results.map(typeName).join(', ') || 'void']);
    }
    return { columns: ['type', 'parameters', 'results'], rows };
  },
  import(r, ctx) {
    const rows = [];
    let index = 0;
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const module = r.name(`import ${i}: module`);
      const field = r.name(`import ${i}: name`);
      const kind = r.byte(`import ${i}: kind`, (v) => EXTERNAL[v] ?? v);
      if (kind === 0) { const type = r.u(`import ${i}: type`); rows.push([index, `${module}.${field}`, `${signature(ctx, index)}`]); index++; void type; }
      else if (kind === 4) { r.byte(`import ${i}: attribute`); r.u(`import ${i}: type`); rows.push(['tag', `${module}.${field}`, '']); }
      else { r.rest(`import ${i}: rest`); break; }
    }
    return { columns: ['function', 'import', 'signature'], rows };
  },
  function(r, ctx) {
    const rows = [];
    const base = ctx.imports.length;
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const type = r.u(`function ${base + i}: type`);
      rows.push([base + i, functionName(ctx, base + i), `type ${type} ${signature(ctx, base + i)}`]);
    }
    return { columns: ['function', 'name', 'signature'], rows };
  },
  table(r) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const type = r.byte(`table ${i}: element type`, typeName);
      const flags = r.u(`table ${i}: limits`);
      const min = r.u(`table ${i}: slots`);
      const max = flags & 1 ? r.u(`table ${i}: most slots`) : '';
      rows.push([i, typeName(type), min, max]);
    }
    return { columns: ['table', 'holds', 'slots', 'at most'], rows };
  },
  memory(r) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const flags = r.u(`memory ${i}: limits`);
      const min = r.u(`memory ${i}: pages`, (v) => `${v} × 64 KiB`);
      const max = flags & 1 ? r.u(`memory ${i}: most pages`) : '';
      rows.push([i, `${min} × 64 KiB`, max]);
    }
    return { columns: ['memory', 'pages', 'at most'], rows };
  },
  tag(r) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) { r.byte(`tag ${i}: attribute`); rows.push([i, `type ${r.u(`tag ${i}: type`)}`]); }
    return { columns: ['tag', 'signature'], rows };
  },
  global(r, ctx) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const index = ctx.globals + i;
      const type = r.byte(`global ${index}: lane`, typeName);
      const mutable = r.byte(`global ${index}: mutable`, (v) => (v ? 'yes' : 'no'));
      rows.push([index, typeName(type), mutable ? 'mutable' : 'constant', r.expression(`global ${index}: initial value`)]);
    }
    return { columns: ['global', 'lane', '', 'initial value'], rows };
  },
  export(r, ctx) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const name = r.name(`export ${i}: name`);
      const kind = r.byte(`export ${i}: kind`, (v) => EXTERNAL[v] ?? v);
      const index = r.u(`export ${i}: index`);
      rows.push([name, EXTERNAL[kind] ?? kind, kind === 0 ? `${index} ${signature(ctx, index)}` : index]);
    }
    return { columns: ['export', 'kind', 'index'], rows };
  },
  start(r, ctx) {
    const index = r.u('function', fn(ctx));
    return { columns: ['runs first'], rows: [[functionName(ctx, index)]] };
  },
  element(r, ctx) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const flags = r.u(`segment ${i}: flags`);
      if (flags !== 0) { r.rest(`segment ${i}…`); break; }
      const offset = r.expression(`segment ${i}: slot`);
      const functions = Array.from({ length: r.u(`segment ${i}: count`) }, () => r.u(`segment ${i}: function`, fn(ctx)));
      rows.push([offset.replace('i32.const ', ''), functions.map((f) => functionName(ctx, f)).join(', ')]);
    }
    return { columns: ['table slot', 'function'], rows };
  },
  code(r, ctx) {
    const rows = [];
    const base = ctx.imports.length;
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const start = r.at;
      const size = r.rawU();
      r.at += size;
      r.mark(start, `body of ${functionName(ctx, base + i)}`, `${size} bytes`);
      rows.push([base + i, functionName(ctx, base + i), size]);
    }
    return { columns: ['function', 'name', 'bytes'], rows };
  },
  data(r) {
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const flags = r.u(`segment ${i}: flags`);
      const at = flags === 0 ? r.expression(`segment ${i}: address`) : flags === 2 ? (r.u(`segment ${i}: memory`), r.expression(`segment ${i}: address`)) : 'passive';
      const bytes = r.skip(r.u(`segment ${i}: length`), `segment ${i}: literals`);
      rows.push([i, String(at).replace('i32.const ', ''), bytes.length]);
    }
    return { columns: ['segment', 'address', 'bytes'], rows };
  },
  name(r, ctx) {
    const rows = [];
    while (!r.done) {
      const sub = r.byte('subsection', (v) => ({ 0: 'module name', 1: 'function names', 2: 'local names' }[v] ?? v));
      const size = r.u('size');
      const end = r.at + size;
      if (sub === 1) {
        for (let n = r.u('count'); n > 0; n--) {
          const index = r.u('function');
          rows.push([index, r.name(`name of function ${index}`).replace(/^"|"$/g, '')]);
        }
      } else if (sub === 0) rows.push(['module', r.name('module name')]);
      else r.skip(end - r.at, 'subsection body');
      if (r.at !== end) throw new RangeError('name: a subsection runs past its size');
    }
    return { columns: ['function', 'name'], rows: rows.map(([a, b]) => [a, typeof b === 'string' ? b.replace(/^"|"$/g, '') : b]) };
  },

  'tinyscript.abi'(r, ctx) {
    const version = r.byte('version');
    r.byte('input memory', (v) => (v ? 'yes: the program reads its input from memory' : 'no'));
    const rows = [];
    if (version === 2) {
      for (let n = r.u('count'), i = 0; i < n; i++) {
        const index = r.u(`record ${i}: function`, fn(ctx));
        const type = ctx.types[ctx.functionTypes[index]] ?? { params: [], results: [] };
        const result = r.byte(`record ${i}: result's source type`, sourceName);
        const params = type.params.map((_, k) => r.byte(`record ${i}: parameter ${k}'s source type`, sourceName));
        const exported = ctx.exports.find((e) => e.kind === 0 && e.index === index)?.name ?? functionName(ctx, index);
        rows.push([exported, signature(ctx, index), `(${params.map(sourceName).join(', ')}) → ${sourceName(result)}`]);
      }
    }
    return { columns: ['export', 'WebAssembly carries', 'JavaScript means'], rows };
  },
  'tinyscript.array-visitor'(r, ctx) {
    r.byte('version', (v) => (v === 2 ? '2: the wide form' : '1: five parameters'));
    const index = r.u('visitor', fn(ctx));
    return { columns: ['visitor'], rows: [[functionName(ctx, index)]] };
  },
  'tinyscript.promise'(r, ctx) {
    const version = r.byte('version');
    const rows = [['promise jobs', functionName(ctx, r.u('promise driver', fn(ctx)))]];
    if (version === 2) rows.push(['async generators', functionName(ctx, r.u('async generator driver', fn(ctx)))]);
    return { columns: ['drives', 'function'], rows };
  },
  'tinyscript.dispatch'(r, ctx) {
    const version = r.byte('version');
    const rows = [];
    const labels = ['dispatch', 'definition driver', 'own value driver', 'iterable driver'];
    for (let i = 0; i < Math.min(version, 4); i++) {
      const value = r.u(labels[i], fnPlusOne(ctx));
      rows.push([labels[i], functionName(ctx, value - 1)]);
    }
    return { columns: ['driver', 'function'], rows };
  },
  'tinyscript.coercion'(r, ctx) {
    r.byte('version');
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const slot = r.u(`adapter ${i}: import`, fn(ctx));
      const adapter = r.u(`adapter ${i}: adapter`, fnPlusOne(ctx));
      rows.push([functionName(ctx, slot), functionName(ctx, adapter - 1)]);
    }
    return { columns: ['built-in', 'converts its arguments in'], rows };
  },
  'tinyscript.functions'(r, ctx) {
    const version = r.byte('version');
    const rows = [];
    while (!r.done) {
      const slot = r.u('table slot');
      const kind = r.byte(`slot ${slot}: kind`, (v) => CALLABLES[v] ?? v);
      const arity = r.u(`slot ${slot}: length`);
      const name = r.u(`slot ${slot}: name`, (v) => `@${v}: ${dataString(ctx, v)}`);
      if (version >= 2) r.byte(`slot ${slot}: argument reach`);
      const index = ctx.slots.get(slot);
      rows.push([slot, index === undefined ? '' : functionName(ctx, index), CALLABLES[kind] ?? kind, arity, dataString(ctx, name)]);
    }
    return { columns: ['slot', 'function', 'kind', 'length', 'name'], rows };
  },
  'tinyscript.intrinsics'(r) {
    const version = r.byte('version');
    const families = r.u('families', (v) => `0x${v.toString(16)}`);
    return { columns: ['version', 'families'], rows: [[version, `0x${families.toString(16)}`]] };
  },
  'tinyscript.regexp'(r) {
    r.byte('version');
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) rows.push([i, r.skip(r.u(`pattern ${i}: length`), `pattern ${i}: program`).length]);
    return { columns: ['pattern', 'program bytes'], rows };
  },
  'tinyscript.session-variables'(r) {
    r.byte('version');
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const name = r.name(`variable ${i}: name`);
      rows.push([name, r.u(`${name}: slot`), r.byte(`${name}: read-only`) ? 'read-only' : '']);
    }
    return { columns: ['variable', 'slot', ''], rows };
  },
  'tinyscript.namespace'(r, ctx) {
    r.byte('version');
    const rows = [];
    for (let n = r.u('count'), i = 0; i < n; i++) {
      for (let count = r.u(`namespace ${i}: exports`), k = 0; k < count; k++) {
        const key = r.u(`namespace ${i}: key`, (v) => `@${v}: ${dataString(ctx, v)}`);
        const binding = r.u(`namespace ${i}: binding global + 1`);
        const flag = r.u(`namespace ${i}: TDZ flag global + 1`);
        const slot = r.u(`namespace ${i}: table slot`);
        const type = r.u(`namespace ${i}: type`, sourceName);
        rows.push([i, dataString(ctx, key), binding ? `global ${binding - 1}` : `slot ${slot}`, flag ? `global ${flag - 1}` : '', sourceName(type)]);
      }
    }
    return { columns: ['namespace', 'export', 'binding', 'TDZ flag', 'type'], rows };
  },
  'tinyscript.positions'(r, ctx) {
    r.byte('version');
    const files = Array.from({ length: r.u('files') }, (_, i) => r.name(`file ${i}`).replace(/^"|"$/g, ''));
    const rows = [];
    let fnIndex = 0, instruction = 0;
    for (let n = r.u('count'), i = 0; i < n; i++) {
      const step = r.u(`position ${i}: next function`, (v) => (v ? `+${v}` : 'same function'));
      const ordinal = r.u(`position ${i}: instruction`);
      const file = r.u(`position ${i}: file`, (v) => files[v] ?? v);
      const line = r.u(`position ${i}: line`);
      const column = r.u(`position ${i}: column`);
      if (i === 0 || step !== 0) instruction = ordinal; else instruction += ordinal;
      fnIndex += step;
      rows.push([functionName(ctx, fnIndex), instruction, `${files[file] ?? file}:${line}:${column}`]);
    }
    return { columns: ['function', 'instruction', 'source'], rows };
  },
  'tinyscript.bc'(r, ctx) {
    r.byte('version');
    const rows = [];
    for (let n = r.u('functions'), i = 0; i < n; i++) {
      const def = r.u(`entry ${i}: defined function`, (v) => functionName(ctx, ctx.imports + v));
      const roots = r.u(`entry ${i}: root registers`);
      const consts = r.u(`entry ${i}: constants`);
      const ops = r.u(`entry ${i}: register ops`);
      const args = r.u(`entry ${i}: arg bytes`);
      const handlers = r.u(`entry ${i}: catch handlers`);
      const pool = r.u(`entry ${i}: pooled constants`);
      r.u(`entry ${i}: suspended frame slots`);
      r.u(`entry ${i}: dropped parameter lanes`);
      if (consts > 0) r.skip(consts * 8, `entry ${i}: constant pool`, `${consts} × 8 bytes`);
      if (pool > 0) r.skip(pool * 8, `entry ${i}: pooled constants`, `${pool} × 8 bytes`);
      if (ops > 0) r.skip(ops * 8, `entry ${i}: register instructions`, `${ops} × 8 bytes`);
      if (args > 0) r.skip(args, `entry ${i}: call argument indices`, `${args} bytes`);
      for (let h = 0; h < handlers; h++) {
        r.u(`entry ${i} handler ${h}: start`);
        r.u(`entry ${i} handler ${h}: end`);
        r.u(`entry ${i} handler ${h}: target`);
        r.byte(`entry ${i} handler ${h}: destination`);
        r.byte(`entry ${i} handler ${h}: tag`);
      }
      rows.push([functionName(ctx, ctx.imports + def), roots, consts, ops, handlers]);
    }
    return { columns: ['function', 'roots', 'constants', 'ops', 'handlers'], rows };
  },
  'tinyscript.modules'(r) {
    r.byte('version');
    const rows = [];
    for (let n = r.u('modules'), i = 0; i < n; i++) {
      const name = r.name(`module ${i}: name`);
      const len = r.u(`module ${i}: source length`);
      if (len > 0) r.skip(len, `module ${i}: source`, `${len} bytes`);
      rows.push([name, `${len} bytes`]);
    }
    return { columns: ['module', 'source'], rows };
  },
  'tinyscript.bc-positions'(r, ctx) {
    return DECODERS['tinyscript.positions'](r, ctx);
  },
  'tinyscript.data'(r) {
    r.byte('version');
    const flags = r.byte('flags', (v) => (v & 1 ? 'exports memory' : 'internal'));
    const bytes = r.end - r.at;
    if (bytes > 0) r.skip(bytes, 'literals', `${bytes} bytes`);
    return { columns: ['flags', 'bytes'], rows: [[flags & 1 ? 'exports memory' : 'internal', bytes]] };
  },
  'tinyscript.interpreted'(r, ctx) {
    r.byte('version');
    const rows = [];
    for (let n = r.u('widths'), i = 0; i < n; i++) {
      const width = r.u(`width ${i}: parameter count`);
      const slot = r.u(`width ${i}: table slot`);
      rows.push([`run_interpreted/${width}`, `slot ${slot}`]);
    }
    for (let n = r.u('functions'), i = 0; i < n; i++) {
      const fn = r.u(`interpreted ${i}`, (v) => functionName(ctx, ctx.imports + v));
      rows.push(['function', functionName(ctx, ctx.imports + fn)]);
    }
    return { columns: ['entry', 'target'], rows };
  },
  'tinyscript.layouts'(r, ctx) {
    r.byte('version');
    const rows = [];
    const count = r.u('layouts');
    for (let i = 0; i < count; i++) {
      const keys = Array.from({ length: r.u(`layout ${count - 1 - i}: keys`) }, (_, k) => r.u(`layout ${count - 1 - i}: key ${k}`, (v) => `@${v}: ${dataString(ctx, v)}`));
      rows.push([count - 1 - i, keys.map((k) => dataString(ctx, k)).join(', ')]);
    }
    return { columns: ['layout', 'keys'], rows: rows.reverse() };
  },
  'tinyscript.sources'(r, ctx) {
    r.byte('version');
    const rows = [];
    while (!r.done) {
      const text = r.name('source text');
      for (let n = r.u('functions'); n > 0; n--) {
        const slot = r.u('table slot');
        const start = r.u(`slot ${slot}: from`);
        const end = r.u(`slot ${slot}: to`);
        const index = ctx.slots.get(slot);
        const units = text.slice(start, end).replace(/\s+/g, ' ');
        rows.push([slot, index === undefined ? '' : functionName(ctx, index), units.length > 64 ? `${units.slice(0, 63)}…` : units]);
      }
    }
    return { columns: ['slot', 'function', 'its text'], rows };
  },
};

export function decode(bytes) {
  const located = split(bytes);
  const ctx = context(bytes, located);
  const header = { name: 'header', id: null, start: 0, end: 8, fields: [], columns: ['magic', 'version'], rows: [] };
  {
    const r = new Reader(bytes, 0, 8, header.fields);
    r.skip(4, 'magic', '\\0asm');
    r.skip(4, 'version', String(new DataView(bytes.buffer, bytes.byteOffset + 4, 4).getUint32(0, true)));
    header.rows.push(['\\0asm', new DataView(bytes.buffer, bytes.byteOffset + 4, 4).getUint32(0, true)]);
  }
  const sections = [header];
  for (const { id, name, start, end } of located) {
    const fields = [];
    const r = new Reader(bytes, start, end, fields);
    r.byte('section id', (v) => (v === 0 ? '0: custom' : `${v}: ${STANDARD[v] ?? '?'}`));
    r.u('size', (v) => `${v} bytes`);
    if (id === 0) r.name('name');
    let table = { columns: [], rows: [] };
    let error = null;
    try {
      const decoder = DECODERS[name];
      if (decoder) table = decoder(r, ctx);
      if (!r.done) r.rest('not decoded');
    } catch (e) {
      error = e.message;
      const from = fields.at(-1)?.end ?? start;
      if (from < end) { r.at = end; r.mark(from, 'not decoded', `${end - from} bytes`); }
    }
    sections.push({ name, id, start, end, fields, ...table, error });
  }
  return { size: bytes.length, bytes, sections, ctx };
}
