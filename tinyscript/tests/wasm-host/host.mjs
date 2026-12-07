// A host for --target wasm-host modules on Node.js's WebAssembly engine (docs/wasm-host.md): it
// instantiates tinyscript-runtime.wasm, gives it the module's bytes, instantiates the module against
// the runtime's exports, and calls the module's exports.

const STATUS = ['OK', 'INVALID', 'UNSUPPORTED', 'LIMIT', 'TRAP', 'YIELD', 'EFFECT', 'DONE', 'SUSPENDED', 'THROWN', 'NOTIFY', 'WAITING'];

// CBOR as the runtime writes a result (ta_tinyscript_read_result_cbor): maps, arrays, text, numbers,
// simple values and bignums.
export function decodeCBOR(bytes) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    let at = 0;
    const length = (info) => {
        if (info < 24) return info;
        if (info === 24) return view.getUint8(at++);
        if (info === 25) { const v = view.getUint16(at); at += 2; return v; }
        if (info === 26) { const v = view.getUint32(at); at += 4; return v; }
        if (info === 27) { const v = view.getBigUint64(at); at += 8; return Number(v) === Number(v) && v <= BigInt(Number.MAX_SAFE_INTEGER) ? Number(v) : v; }
        throw new Error(`CBOR length ${info}`);
    };
    const item = () => {
        const head = view.getUint8(at++), major = head >> 5, info = head & 31;
        switch (major) {
        case 0: return length(info);
        case 1: { const n = length(info); return typeof n === 'bigint' ? -1n - n : -1 - n; }
        case 2: { const n = length(info); const b = bytes.subarray(at, at + n); at += n; return b; }
        case 3: { const n = length(info); const s = new TextDecoder().decode(bytes.subarray(at, at + n)); at += n; return s; }
        case 4: { const n = length(info); const a = []; for (let i = 0; i < n; i++) a.push(item()); return a; }
        case 5: { const n = length(info); const o = {}; for (let i = 0; i < n; i++) { const k = item(); o[k] = item(); } return o; }
        case 6: {
            const tag = length(info), value = item();
            if (tag === 2 || tag === 3) {
                let n = 0n;
                for (const byte of value) n = (n << 8n) | BigInt(byte);
                return tag === 2 ? n : -1n - n;
            }
            return value;
        }
        case 7:
            if (info === 20) return false;
            if (info === 21) return true;
            if (info === 22) return null;
            if (info === 23) return undefined;
            if (info === 25) { const v = getFloat16(view, at); at += 2; return v; }
            if (info === 26) { const v = view.getFloat32(at); at += 4; return v; }
            if (info === 27) { const v = view.getFloat64(at); at += 8; return v; }
        }
        throw new Error(`CBOR head ${head}`);
    };
    return item();
}

// The CBOR of a reply: unsigned integers, null and numbers.
export function encodeCBOR(value) {
    const bytes = [];
    const head = (major, n) => {
        if (n < 24) bytes.push((major << 5) | n);
        else if (n < 256) bytes.push((major << 5) | 24, n);
        else if (n < 65536) bytes.push((major << 5) | 25, n >> 8, n & 255);
        else if (n < 2 ** 32) bytes.push((major << 5) | 26, n >>> 24, (n >> 16) & 255, (n >> 8) & 255, n & 255);
        else { bytes.push((major << 5) | 27); const big = BigInt(n); for (let i = 7; i >= 0; i--) bytes.push(Number((big >> BigInt(8 * i)) & 255n)); }
    };
    const item = (v) => {
        if (v === null) bytes.push(0xf6);
        else if (Array.isArray(v)) { head(4, v.length); v.forEach(item); }
        else if (Number.isInteger(v) && v >= 0 && v <= Number.MAX_SAFE_INTEGER) head(0, v);
        else if (typeof v === 'number') { const b = new Uint8Array(8); new DataView(b.buffer).setFloat64(0, v); bytes.push(0xfb, ...b); }
        else throw new Error(`cannot encode ${v}`);
    };
    item(value);
    return Uint8Array.from(bytes);
}

// An unsigned LEB128 number at input.at, which moves past it.
function leb(input) {
    let value = 0, shift = 0, byte;
    do {
        byte = input.bytes[input.at++];
        value += (byte & 127) * 2 ** shift;
        shift += 7;
    } while (byte & 128);
    return value;
}

// The contents of a module's custom sections of that name, after the name, as WebAssembly.Module
// gives them, from its bytes.
function customSections(bytes, name) {
    const found = [], input = { bytes, at: 8 }, wanted = new TextEncoder().encode(name);
    while (input.at < bytes.length) {
        const kind = bytes[input.at++], size = leb(input), end = input.at + size;
        if (kind === 0) {
            const length = leb(input), named = bytes.subarray(input.at, input.at + length);
            if (named.length === wanted.length && named.every((b, i) => b === wanted[i])) found.push(bytes.slice(input.at + length, end).buffer);
        }
        input.at = end;
    }
    return found;
}

function getFloat16(view, at) {
    const half = view.getUint16(at), exponent = (half >> 10) & 31, fraction = half & 1023, sign = half >> 15 ? -1 : 1;
    if (exponent === 0) return sign * fraction * 2 ** -24;
    if (exponent === 31) return fraction ? NaN : sign * Infinity;
    return sign * (1 + fraction / 1024) * 2 ** (exponent - 15);
}

// The text tinyscript run prints for a result: JSON, bigints in full.
export function resultText(value) {
    if (value === undefined) return '';
    if (typeof value === 'bigint') return value.toString();
    return JSON.stringify(value, (key, v) => (typeof v === 'bigint' ? `${v}` : v));
}

export class Runtime {
    // runtime: the bytes of tinyscript-runtime.wasm, or a compiled WebAssembly.Module of them.
    static async load(runtime) {
        const module = runtime instanceof WebAssembly.Module ? runtime : await WebAssembly.compile(runtime);
        return new Runtime(module);
    }

    constructor(module) {
        this.module = module;
        this.output = [];
    }

    // Opens a realm for the module's bytes and instantiates the module against it.
    async open(bytes) {
        const runtime = await this.start();
        const program = bytes instanceof WebAssembly.Module ? bytes : await WebAssembly.compile(bytes);
        this.openRealm(bytes);
        this.programModule = program;
        this.program = (await this.instantiate(program)).exports;
        this.bind(WebAssembly.Module.customSections(program, 'tinyscript.interpreted'));
        return this;
    }

    // A merged module (tinyscript compile --link): the runtime and the program are one instance, and
    // the program's own bytes, which the runtime prepares, are its custom section tinyscript.module.
    async openMerged() {
        const [embedded] = WebAssembly.Module.customSections(this.module, 'tinyscript.module');
        if (!embedded) throw new Error('not a merged module: no tinyscript.module section');
        const runtime = await this.start();
        const bytes = new Uint8Array(embedded);
        this.openRealm(bytes);
        this.program = runtime;
        this.bind(customSections(bytes, 'tinyscript.interpreted'));
        return this;
    }

    async start() {
        const instance = await WebAssembly.instantiate(this.module, { tinyscript_host: { service: (at) => this.service(at) } });
        this.runtime = instance.exports;
        return this.runtime;
    }

    openRealm(bytes) {
        const runtime = this.runtime;
        const at = runtime.ta_wasm_host_allocate(bytes.length);
        new Uint8Array(runtime.memory.buffer, at, bytes.length).set(bytes);
        const status = runtime.ta_wasm_host_open(at, bytes.length);
        if (status !== 0) throw new Error(`ta_wasm_host_open: ${STATUS[status] ?? status}`);
    }

    // The globals functions go in the runtime's table, where its runs of its own call them, and the
    // runtime's run_interpreted/N in the slots of the program's table that tinyscript.interpreted
    // names; then the program's top level runs.
    bind(interpreted) {
        const runtime = this.runtime;
        const table = runtime.__indirect_function_table;
        table.set(runtime.ta_wasm_host_save_slot(), this.program['tinyscript.save_globals']);
        table.set(runtime.ta_wasm_host_load_slot(), this.program['tinyscript.load_globals']);
        if (this.program['tinyscript.call']) table.set(runtime.ta_wasm_host_call_slot(), this.program['tinyscript.call']);
        for (const section of interpreted) {
            const input = { bytes: new Uint8Array(section), at: 1 };
            for (let slots = leb(input); slots > 0; slots--) {
                const width = leb(input), slot = leb(input);
                this.program['tinyscript.table'].set(slot, runtime[`run_interpreted/${width}`]);
            }
        }
        const bound = runtime.ta_wasm_host_bind();
        if (bound !== 0) throw new Error(`ta_wasm_host_bind: ${STATUS[bound] ?? bound}`);
        if (this.program['tinyscript.start']) this.call('tinyscript.start');
    }

    async instantiate(program) {
        try {
            return await WebAssembly.instantiate(program, { tinyscript: this.runtime });
        } catch (error) {
            throw this.translate(error);
        }
    }

    // A call of the module's export: its result as a value the runtime converts, or a thrown Error
    // whose message is what tinyscript run reports.
    call(name, ...args) {
        return this.value(this.run(name, ...args), this.resultType(name));
    }

    // The same call, its result left as the export gives it, unconverted.
    run(name, ...args) {
        const runtime = this.runtime;
        runtime.ta_wasm_host_enter();
        try {
            const result = this.program[name](...args);
            // The drain may collect: a value's bits stay rooted while the host holds them.
            if (typeof result === 'bigint') runtime.ta_wasm_host_keep(result);
            runtime.ta_wasm_host_drain();
            return result;
        } catch (error) {
            throw this.translate(error);
        }
    }

    resultType(name) {
        this.resultTypes ??= new Map();
        if (!this.resultTypes.has(name)) this.resultTypes.set(name, this.exportResult(name));
        return this.resultTypes.get(name);
    }

    exportResult(name) {
        const runtime = this.runtime, bytes = new TextEncoder().encode(name);
        const at = runtime.ta_wasm_host_allocate(bytes.length);
        new Uint8Array(runtime.memory.buffer, at, bytes.length).set(bytes);
        return runtime.ta_wasm_host_export_result(at, bytes.length);
    }

    value(result, type = 0x7c) {
        const runtime = this.runtime;
        if (result === undefined) return undefined;
        const bits = typeof result === 'bigint' ? result : runtime.ta_wasm_host_box(type, Number(result));
        const status = runtime.ta_wasm_host_result(bits);
        if (status !== 0) throw new Error(`result: ${STATUS[status] ?? status}`);
        return this.resultBytes();
    }

    resultBytes() {
        const runtime = this.runtime, at = runtime.ta_wasm_host_result_bytes(), length = runtime.ta_wasm_host_result_length();
        return decodeCBOR(new Uint8Array(runtime.memory.buffer, at, length).slice());
    }

    // A host request or notification the runtime stopped at (ta_host_service): console.write is
    // written to standard output, clock.now and random.next answered, as tinyscript run does.
    service(at) {
        const memory = this.runtime.memory.buffer, fields = new Uint32Array(memory, at, 5);
        const frame = decodeCBOR(new Uint8Array(memory, fields[0], fields[1]).slice());
        const [kind, ...rest] = frame;
        const [id, method, args] = kind === 4 ? [0, ...rest] : rest;
        if (method === 'console.write') this.write(args[0]);
        if (kind === 4) return;
        const value = method === 'clock.now' ? Date.now() : method === 'random.next' ? Math.random() : null;
        const reply = encodeCBOR([2, id, value]);
        if (reply.length > fields[3]) throw new Error('reply too large');
        new Uint8Array(memory, fields[2], reply.length).set(reply);
        new Uint32Array(memory, at, 5)[4] = reply.length;
    }

    write(value) {
        const text = typeof value === 'string' ? value : typeof value === 'number' ? String(value) : typeof value === 'bigint' ? value.toString() :
            value instanceof Uint8Array ? new TextDecoder().decode(value) : String(value);
        this.output.push(text);
        if (this.onOutput) this.onOutput(`${text}\n`);
    }

    translate(error) {
        const runtime = this.runtime;
        if (error instanceof WebAssembly.Exception && error.is(runtime.exception)) {
            const bits = error.getArg(runtime.exception, 0);
            const value = this.value(bits);
            const text = runtime.ta_wasm_host_describe(bits) === 0 ? this.resultBytes() : JSON.stringify(value);
            const thrown = new Error(`uncaught exception: ${text}`);
            thrown.value = value;
            return thrown;
        }
        if (error instanceof WebAssembly.RuntimeError) {
            const status = runtime.ta_wasm_host_status();
            const named = STATUS[status] ?? status, length = runtime.ta_wasm_host_reason_length();
            const reason = length ? `: ${new TextDecoder().decode(new Uint8Array(runtime.memory.buffer, runtime.ta_wasm_host_reason(), length))}` : '';
            error.message = `${error.message} [runtime status ${named}${reason}]`;
        }
        return error;
    }
}
