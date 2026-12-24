// A host for --target wasm modules on Node.js's WebAssembly engine (docs/wasm-host.md): it
// instantiates tinyscript-runtime.wasm, gives it the module's bytes, instantiates the module against
// the runtime's exports, and calls the module's exports.

import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { performance } from 'node:perf_hooks';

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

// A JSON text as CBOR, as the CLI's --locale-data and --time-zone-data answer: objects as maps in
// the file's order (JSON.parse would move integer-like keys first), arrays, text, numbers (whole
// ones as integers), booleans and null.
export function jsonCBOR(text) {
    let at = 0;
    const space = () => { while (/\s/.test(text[at] ?? '')) at++; };
    const token = (pattern) => {
        pattern.lastIndex = at;
        const match = pattern.exec(text);
        if (!match) throw new Error(`JSON at ${at}`);
        at = pattern.lastIndex;
        return JSON.parse(match[0]);
    };
    const expect = (c) => { space(); if (text[at++] !== c) throw new Error(`JSON at ${at - 1}: expected ${c}`); };
    const value = (out) => {
        space();
        const c = text[at];
        if (c !== '{' && c !== '[') {
            cborItem(out, token(c === '"' ? /"(?:[^"\\]|\\.)*"/y : /true|false|null|-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?/y));
            return;
        }
        const object = c === '{', close = object ? '}' : ']', members = [];
        let count = 0;
        at++;
        space();
        while (text[at] !== close) {
            if (count) expect(',');
            if (object) {
                space();
                cborItem(members, token(/"(?:[^"\\]|\\.)*"/y));
                expect(':');
            }
            value(members);
            count++;
            space();
        }
        at++;
        cborHead(out, object ? 5 : 4, count);
        for (const b of members) out.push(b);
    };
    const bytes = [];
    value(bytes);
    return Uint8Array.from(bytes);
}

function cborHead(bytes, major, n) {
    if (n < 24) bytes.push((major << 5) | n);
    else if (n < 256) bytes.push((major << 5) | 24, n);
    else if (n < 65536) bytes.push((major << 5) | 25, n >> 8, n & 255);
    else if (n < 2 ** 32) bytes.push((major << 5) | 26, n >>> 24, (n >> 16) & 255, (n >> 8) & 255, n & 255);
    else { bytes.push((major << 5) | 27); const big = BigInt(n); for (let i = 7; i >= 0; i--) bytes.push(Number((big >> BigInt(8 * i)) & 255n)); }
}

// One value of a reply: null, booleans, whole numbers as integers, other numbers as binary64, text,
// arrays and CBOR already encoded (a Uint8Array).
function cborItem(bytes, v) {
    if (v === undefined) bytes.push(0xf7);
    else if (v === null) bytes.push(0xf6);
    else if (v === false || v === true) bytes.push(v ? 0xf5 : 0xf4);
    else if (v instanceof Uint8Array) for (const b of v) bytes.push(b);
    else if (Array.isArray(v)) { cborHead(bytes, 4, v.length); for (const item of v) cborItem(bytes, item); }
    else if (typeof v === 'string') { const encoded = new TextEncoder().encode(v); cborHead(bytes, 3, encoded.length); for (const b of encoded) bytes.push(b); }
    else if (Number.isInteger(v) && v >= 0 && v <= Number.MAX_SAFE_INTEGER && !Object.is(v, -0)) cborHead(bytes, 0, v);
    else if (Number.isInteger(v) && v < 0 && v >= -Number.MAX_SAFE_INTEGER) cborHead(bytes, 1, -1 - v);
    else if (typeof v === 'number') { const b = new Uint8Array(8); new DataView(b.buffer).setFloat64(0, v); bytes.push(0xfb, ...b); }
    else throw new Error(`cannot encode ${v}`);
}

// The CBOR of a reply.
export function encodeCBOR(value) {
    const bytes = [];
    cborItem(bytes, value);
    return Uint8Array.from(bytes);
}

// An unsigned LEB128 number at input.at, which moves past it.
function leb(input) {
    let value = 0;
    for (let shift = 0; shift < 35; shift += 7) {
        if (input.at >= input.bytes.length) throw new Error('truncated unsigned LEB128');
        const byte = input.bytes[input.at++];
        if (shift === 28 && (byte & 240)) throw new Error('unsigned LEB128 overflow');
        value += (byte & 127) * 2 ** shift;
        if (!(byte & 128)) return value;
    }
    throw new Error('unsigned LEB128 overflow');
}

function continuationSlots(sections) {
    if (sections.length > 1) throw new Error('duplicate continuation metadata');
    return sections.map((section) => {
        const bytes = new Uint8Array(section);
        if (bytes[0] !== 2)
            throw new Error('incompatible tinyscript.continuations version: expected 2; recompile the program');
        return leb({ bytes, at: 1 });
    });
}

// Custom payloads from executable WASM or non-executable TSM metadata. Never compile metadata
// just to inspect its sections: it deliberately has locals declarations instead of code.
export function customSections(bytes, name) {
    const wasm = [0, 97, 115, 109, 1, 0, 0, 0], metadata = [84, 83, 77, 0, 1, 0, 0, 0];
    const matches = header => bytes.length >= 8 && header.every((byte, index) => bytes[index] === byte);
    const declarations = matches(metadata);
    if (!declarations && !matches(wasm)) throw new Error('invalid WebAssembly or tinyscript.metadata header');
    const found = [], input = { bytes, at: 8 }, wanted = new TextEncoder().encode(name);
    while (input.at < bytes.length) {
        const kind = bytes[input.at++], size = leb(input), end = input.at + size;
        if (end > bytes.length) throw new Error('truncated WebAssembly or metadata section');
        if (declarations && kind === 10) throw new Error('tinyscript.metadata contains executable code');
        if (kind === 0) {
            const section = { bytes: bytes.subarray(input.at, end), at: 0 };
            const length = leb(section);
            if (length > section.bytes.length - section.at) throw new Error('truncated custom section name');
            const named = section.bytes.subarray(section.at, section.at + length);
            if (named.length === wanted.length && named.every((b, i) => b === wanted[i]))
                found.push(Uint8Array.from(section.bytes.subarray(section.at + length)).buffer);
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
        this.dynamicInstances = new Map();
        this.dynamicLinks = 0;
        this.dynamicCalls = 0;
        this.timers = new Map();
        this.timerWait = new Int32Array(new SharedArrayBuffer(4));
    }

    // Opens a realm for the module's bytes and instantiates the module against it.
    async open(bytes) {
        const program = bytes instanceof WebAssembly.Module ? bytes : await WebAssembly.compile(bytes);
        const continuations = WebAssembly.Module.customSections(program, 'tinyscript.continuations');
        continuationSlots(continuations);
        await this.start();
        this.openRealm(bytes);
        this.programModule = program;
        this.program = (await this.instantiate(program)).exports;
        this.bind(continuations);
        return this;
    }

    // A merged module (tinyscript compile --link): the runtime and the program are one instance, and
    // non-executable guest declarations are in its custom section tinyscript.metadata.
    async openMerged() {
        const metadata = WebAssembly.Module.customSections(this.module, 'tinyscript.metadata');
        if (metadata.length !== 1) throw new Error('expected one tinyscript.metadata section');
        const [embedded] = metadata;
        const bytes = new Uint8Array(embedded);
        if (bytes.length < 8 || ![84, 83, 77, 0, 1, 0, 0, 0].every((byte, index) => bytes[index] === byte))
            throw new Error('invalid tinyscript.metadata header');
        const continuations = customSections(bytes, 'tinyscript.continuations');
        continuationSlots(continuations);
        const runtime = await this.start();
        this.openRealm(bytes);
        this.program = runtime;
        this.bind(continuations);
        return this;
    }

    async start() {
        const instance = await WebAssembly.instantiate(this.module, { tinyscript_host: {
            service: (at) => this.service(at), link: (at) => this.link(at), execute: (at) => this.execute(at),
        } });
        this.runtime = instance.exports;
        const runtime = this.runtime;
        const bytes = new Uint8Array(runtime.memory.buffer, runtime.ta_wasm_host_builtins_image(), runtime.ta_wasm_host_builtins_length());
        const builtinsModule = await WebAssembly.compile(bytes);
        const imports = { ...runtime };
        for (const [name, value] of Object.entries(runtime))
            if (name.startsWith('tinyscript.private.')) imports[name.slice('tinyscript.private.'.length)] = value;
        this.builtins = (await WebAssembly.instantiate(builtinsModule, { tinyscript: imports })).exports;
        const table = runtime.__indirect_function_table;
        table.set(runtime.ta_wasm_host_builtins_globals_slot(), this.builtins['tinyscript.globals']);
        table.set(runtime.ta_wasm_host_builtins_resume_slot(), this.builtins['tinyscript.resume']);
        for (const slot of continuationSlots(WebAssembly.Module.customSections(builtinsModule, 'tinyscript.continuations')))
            this.builtins['tinyscript.table'].set(slot, runtime.continuation);
        return this.runtime;
    }

    // Dynamic compilation happens during a synchronous guest call, so instantiation must finish
    // synchronously too. Publish only after globals and continuation imports are linked.
    link(at) {
        const runtime = this.runtime;
        const [bytes, length, identity, globals] = new Uint32Array(runtime.memory.buffer, at, 4);
        if (!length) { this.dynamicInstances.delete(identity); return 1; }
        try {
            const module = new WebAssembly.Module(new Uint8Array(runtime.memory.buffer, bytes, length));
            if (WebAssembly.Module.customSections(module, 'tinyscript.bc').length) throw new Error('dynamic WASM contains bytecode');
            const slots = continuationSlots(WebAssembly.Module.customSections(module, 'tinyscript.continuations'));
            const instance = new WebAssembly.Instance(module, { tinyscript: runtime });
            instance.exports['tinyscript.globals'](globals);
            for (const slot of slots) instance.exports['tinyscript.table'].set(slot, runtime.continuation);
            this.dynamicInstances.set(identity, instance);
            this.dynamicLinks++;
            return 1;
        } catch (error) {
            this.dynamicLinkError = error;
            return 0;
        }
    }

    execute(at) {
        const runtime = this.runtime;
        const [identity, slot, window, lane] = new Uint32Array(runtime.memory.buffer, at, 4);
        const instance = this.dynamicInstances.get(identity);
        if (!instance) throw new Error('dynamic WASM instance is not linked');
        this.dynamicCalls++;
        try {
            if (slot === 0xfffffffe) return instance.exports['tinyscript.resume'](lane, window);
            if (slot !== 0xffffffff) return instance.exports['tinyscript.call'](slot, window);
            const result = instance.exports.main();
            const view = new DataView(runtime.memory.buffer);
            if (lane === 0x7e) view.setBigInt64(window, result, true);
            else view.setFloat64(window, Number(result ?? 0), true);
            return 0;
        } catch (error) {
            if (!(error instanceof WebAssembly.Exception) || !error.is(runtime.exception)) throw error;
            new DataView(runtime.memory.buffer).setBigInt64(window, error.getArg(runtime.exception, 0), true);
            return 1;
        }
    }

    openRealm(bytes) {
        const runtime = this.runtime;
        const at = runtime.ta_wasm_host_allocate(bytes.length);
        new Uint8Array(runtime.memory.buffer, at, bytes.length).set(bytes);
        const status = runtime.ta_wasm_host_open(at, bytes.length);
        if (status !== 0) throw new Error(`ta_wasm_host_open: ${STATUS[status] ?? status}`);
    }

    // Compiled continuations re-enter through tinyscript.resume; the runtime helper only saves and
    // returns completions. It never executes a second copy of the guest body.
    bind(continuations) {
        const runtime = this.runtime;
        const table = runtime.__indirect_function_table;
        table.set(runtime.ta_wasm_host_globals_slot(), this.program['tinyscript.globals']);
        if (this.program['tinyscript.call']) table.set(runtime.ta_wasm_host_call_slot(), this.program['tinyscript.call']);
        table.set(runtime.ta_wasm_host_resume_slot(), this.program['tinyscript.resume']);
        for (const slot of continuationSlots(continuations)) this.program['tinyscript.table'].set(slot, runtime.continuation);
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
        const result = this.run(name, ...args);
        if (result === undefined) return undefined;
        const runtime = this.runtime;
        const bits = typeof result === 'bigint' ? result : runtime.ta_wasm_host_box(this.resultType(name), Number(result));
        const settlement = runtime.ta_wasm_host_settled(bits);
        if (settlement === 0) throw new Error(`${name}'s promise is still pending`);
        if (settlement === 2) {
            const reason = runtime.ta_wasm_host_settled_value();
            const value = this.value(reason);
            const text = runtime.ta_wasm_host_describe(reason) === 0 ? this.resultBytes() : JSON.stringify(value);
            const thrown = new Error(`uncaught exception: ${text}`);
            thrown.value = value;
            throw thrown;
        }
        return this.value(settlement === 1 ? runtime.ta_wasm_host_settled_value() : bits);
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
            for (let reply; (reply = this.nextReply());) {
                const at = runtime.ta_wasm_host_allocate(reply.length);
                new Uint8Array(runtime.memory.buffer, at, reply.length).set(reply);
                const status = runtime.ta_wasm_host_reply(at, reply.length);
                if (status !== 0) throw new Error(`reply: ${STATUS[status] ?? status}`);
                runtime.ta_wasm_host_drain();
            }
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

    // The CBOR of a JSON file, or null when it is missing.
    static jsonFile(path) {
        let text;
        try { text = readFileSync(path, 'utf8'); } catch { return null; }
        return jsonCBOR(text);
    }

    // intl.localeData's answer, as tinyscript run --locale-data gives it: localeData/<tag>.json, the
    // tag shortened a subtag at a time until a file is found; null when none is.
    localeAnswer(tag) {
        for (let name = typeof tag === 'string' && this.localeData ? tag : ''; name; name = name.includes('-') ? name.slice(0, name.lastIndexOf('-')) : '') {
            const data = Runtime.jsonFile(join(this.localeData, `${name}.json`));
            if (data) return data;
        }
        return null;
    }

    // intl.timeZone's answer, as tinyscript run --time-zone-data gives it: timeZoneData/<name>.json,
    // each part of the name matched ignoring case; null for the default zone or a name with no file.
    timeZoneAnswer(name) {
        if (typeof name !== 'string' || !name || name.includes('..') || !this.timeZoneData) return null;
        let path = this.timeZoneData;
        const parts = `${name}.json`.split('/');
        for (const part of parts) {
            let entries;
            try { entries = readdirSync(path); } catch { return null; }
            const found = entries.find((entry) => entry === part) ?? entries.find((entry) => entry.toLowerCase() === part.toLowerCase());
            if (!found) return null;
            path = join(path, found);
        }
        return Runtime.jsonFile(path);
    }

    // intl.calendarData's answer, as tinyscript run --locale-data gives it: the CBOR reply in
    // localeData/calendars/<name>.cbor, written as it is; null without one.
    calendarAnswer(name) {
        if (typeof name !== 'string' || !/^[a-z-]+$/.test(name) || !this.localeData) return null;
        try { return new Uint8Array(readFileSync(join(this.localeData, 'calendars', `${name}.cbor`))); } catch { return null; }
    }

    // Another request's answer, as tinyscript run --host-replies gives it: hostReplies/METHOD/NAME.json,
    // NAME the request's first argument; null when there is no such file.
    replyAnswer(method, name) {
        const part = (text) => typeof text === 'string' && text && text !== '.' && text !== '..' && !/[/\0]/.test(text);
        if (!this.hostReplies || !part(method) || !part(name)) return null;
        return Runtime.jsonFile(join(this.hostReplies, method, `${name}.json`));
    }

    // One selector for in-call service polls and between-call drains. Compare absolute timer,
    // atomic timeout and notify times, even when several events are already overdue. Infinite
    // waitAsync requests alone do not keep the loop alive. No guest call is re-entered here.
    nextReply() {
        let next, atomic = false;
        for (const timer of this.timers.values())
            if (!next || timer.deadline < next.deadline) next = timer;
        for (const waiter of this.atomicWaiters ?? []) {
            if (Number.isFinite(waiter.deadline) && (!next || waiter.deadline <= next.deadline)) {
                // Preserve FIFO for waiters with the same wake time.
                if (atomic && waiter.deadline === next.deadline) continue;
                next = waiter;
                atomic = true;
            }
        }
        if (!next || !Number.isFinite(next.deadline)) return null;
        for (let wait; (wait = next.deadline - performance.now()) > 0;)
            this.atomicSleep(wait);
        if (atomic) {
            this.atomicWaiters.splice(this.atomicWaiters.indexOf(next), 1);
            return encodeCBOR([2, next.id, next.woken ? 'ok' : 'timed-out']);
        }
        this.timers.delete(next.id);
        return encodeCBOR([2, next.id, undefined]);
    }

    // A host request or notification the runtime stopped at (ta_host_service): console.write is
    // written to standard output, clock.now and random.next answered, and intl.localeData,
    // intl.calendarData and intl.timeZone from the localeData and timeZoneData directories when they are set, as
    // tinyscript run does.
    service(at) {
        const memory = this.runtime.memory.buffer, fields = new Uint32Array(memory, at, 5);
        if (!fields[1]) {
            const reply = this.nextReply();
            if (reply) {
                if (reply.length > fields[3]) throw new Error('reply too large');
                new Uint8Array(memory, fields[2], reply.length).set(reply);
                fields[4] = reply.length;
            }
            return;
        }
        const frame = decodeCBOR(new Uint8Array(memory, fields[0], fields[1]).slice());
        const [kind, ...rest] = frame;
        const [id, method, args] = kind === 4 ? [0, ...rest] : rest;
        if (kind === 1 && method === 'timer.set') {
            this.timers.set(id, { id, deadline: performance.now() + args[0] });
            return;
        }
        if (kind === 4 && method === 'timer.cancel') this.timers.delete(args[0]);
        if (method === 'console.write') this.write(args[0]);
        if (kind === 4) return;
        const value = method.startsWith('atomics.') ? this.atomics(method, args) :
            method === 'clock.now' ? Date.now() : method === 'random.next' ? Math.random() :
            method === 'intl.localeData' ? this.localeAnswer(args[0]) : method === 'intl.timeZone' ? this.timeZoneAnswer(args[0]) :
            method === 'intl.calendarData' ? this.calendarAnswer(args[0]) : this.replyAnswer(method, args[0]);
        const reply = encodeCBOR([2, id, value]);
        if (reply.length > fields[3]) throw new Error('reply too large');
        new Uint8Array(memory, fields[2], reply.length).set(reply);
        new Uint32Array(memory, at, 5)[4] = reply.length;
    }

    // The shared provider's wasm32 descriptor, named by [generation:32, address:32]. Resolve on
    // every request: memory.grow detaches old JavaScript views. Waiters retain ids, not views.
    sharedBlock(shared) {
        const id = BigInt(shared[0]), address = Number(id & 0xffffffffn);
        const memory = this.runtime.memory.buffer;
        if (!address || address % 8 || address + 28 > memory.byteLength) throw new Error('invalid shared descriptor');
        const descriptor = new DataView(memory, address, 28);
        const data = descriptor.getUint32(0, true), maximum = descriptor.getUint32(4, true), length = descriptor.getUint32(8, true);
        if (descriptor.getBigUint64(16, true) !== id || !data || data % 8 || length > maximum ||
            data + maximum > memory.byteLength || descriptor.getUint32(24, true) > 1) throw new Error('invalid shared block');
        return { id, data, length };
    }

    atomics(method, args) {
        const block = this.sharedBlock(args[0]), index = args[1], now = performance.now();
        this.atomicWaiters ??= [];
        if (method === 'atomics.notify') {
            let woken = 0;
            for (const waiter of this.atomicWaiters) {
                if (woken >= args[2]) break;
                if (waiter.block !== block.id || waiter.index !== index || waiter.woken || waiter.deadline <= now) continue;
                waiter.woken = true;
                waiter.deadline = now;
                woken++;
            }
            return woken;
        }
        if (method !== 'atomics.wait' && method !== 'atomics.waitAsync') throw new Error(`unknown method ${method}`);
        const size = args[2], expected = args[3], timeout = args[4];
        if ((size !== 4 && size !== 8) || !Number.isInteger(index) || index < 0 || index % size || index + size > block.length)
            throw new Error('invalid atomic element');
        const view = new DataView(this.runtime.memory.buffer, block.data + index, size);
        const equal = size === 8 ? view.getBigInt64(0, true) === BigInt.asIntN(64, BigInt(expected)) :
            view.getInt32(0, true) === (Number(expected) | 0);
        if (!equal) return 'not-equal';
        if (timeout === 0) return 'timed-out';
        if (method === 'atomics.wait') {
            this.atomicSleep(timeout);
            return 'timed-out';
        }
        this.atomicWaiters.push({ block: block.id, index, id: args[5], deadline: now + timeout, woken: false });
        return 'async';
    }

    atomicSleep(milliseconds) {
        Atomics.wait(this.timerWait, 0, 0, milliseconds);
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
