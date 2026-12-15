// The suites harness's three engines, each running one program's main against a NodeHost
// (host.mjs) until its promise settles and no host work is left:
//
//   quickjs-wasi   the program's JavaScript (compile.xq's flat modules, types erased) on
//                  quickjs-ng compiled to WebAssembly; tinyscript:host's calls reach the
//                  NodeHost through host functions
//   interpreted    Backend A: the program's register code (tinyscript build --target bytecode)
//                  on tinyscript-runtime.wasm's interpreter (ta_wasm_run_*), host frames
//                  answered by the NodeHost
//   wasm-host      Backend B: the --target wasm module on Node.js's WebAssembly engine,
//                  linked with tinyscript-runtime.wasm (tests/wasm-host/host.mjs), host frames
//                  answered by the same NodeHost
//
// Each returns {result} or {error}: the uncaught exception's text, or why the engine stopped.

import { QuickJS, EvalFlags } from '../../corpus/vendor/quickjs-wasi@3.6.2/dist/index.js';
import { Runtime } from '../../tests/wasm-host/host.mjs';
import { decodeCBOR, encodeCBOR as encode } from '../../protocol/cbor.mjs';

const decode = (bytes) => decodeCBOR(bytes, { allowBytes: true });
import { REPLY } from './host.mjs';

const STATUS = ['OK', 'INVALID', 'UNSUPPORTED', 'LIMIT', 'TRAP', 'YIELD', 'EFFECT', 'DONE', 'SUSPENDED', 'THROWN', 'NOTIFY', 'WAITING'];

function copyIn(exports, bytes) {
    const at = exports.ta_wasm_host_allocate(bytes.length);
    new Uint8Array(exports.memory.buffer, at, bytes.length).set(bytes);
    return at;
}

function outputBytes(exports) {
    const at = exports.ta_wasm_host_result_bytes(), length = exports.ta_wasm_host_result_length();
    return new Uint8Array(exports.memory.buffer, at, length).slice();
}

// -- Backend A ---------------------------------------------------------------------------------

export async function runInterpreted(runtime, image, host) {
    const instance = await WebAssembly.instantiate(runtime, {
        tinyscript_host: { service() { throw new Error('the interpreter asked tinyscript_host.service'); } },
    });
    const rt = instance.exports;
    const opened = rt.ta_wasm_run_open(copyIn(rt, image), image.length);
    if (opened !== 0) return { error: `ta_wasm_run_open: ${STATUS[opened] ?? opened}` };
    const reply = (frame) => {
        const bytes = encode(frame);
        const status = rt.ta_wasm_run_reply(copyIn(rt, bytes), bytes.length);
        if (status !== 0) throw new Error(`reply refused: ${STATUS[status] ?? status}`);
    };
    let status = rt.ta_wasm_run_step();
    for (;;) {
        const named = STATUS[status];
        if (named === 'EFFECT' || named === 'NOTIFY') {
            const message = new Uint8Array(rt.memory.buffer, rt.ta_wasm_run_message(), rt.ta_wasm_run_message_length()).slice();
            const answer = host.serviceFrame(decode(message));
            if (answer) reply(answer);
        } else if (named === 'WAITING') {
            const frame = await host.next();
            if (!frame) return { error: 'the module start waits with no request pending' };
            reply(frame);
        } else if (named === 'DONE') {
            if (host.pending) {
                const frame = await host.next();
                if (frame) {
                    reply(frame);
                    status = rt.ta_wasm_run_jobs();
                    if (STATUS[status] === 'OK') status = rt.ta_wasm_run_step();
                    continue;
                }
            }
            if (!rt.ta_wasm_run_has_result()) return { result: undefined };
            const read = rt.ta_wasm_run_result();
            return read === 0 ? { result: decode(outputBytes(rt)) } : { error: `result: ${STATUS[read] ?? read} (a rejected or pending promise)` };
        } else if (named === 'THROWN') {
            if (rt.ta_wasm_run_exception() !== 0) return { error: 'uncaught exception' };
            const bytes = outputBytes(rt), length = new DataView(bytes.buffer).getUint32(0, true);
            const utf16 = new TextDecoder('utf-16le');
            const name = utf16.decode(bytes.subarray(4, 4 + length)), message = utf16.decode(bytes.subarray(4 + length));
            return { error: `uncaught exception: ${name || 'Error'}${message ? `: ${message}` : ''}` };
        } else if (named !== 'YIELD') {
            const length = rt.ta_wasm_run_message_length();
            const reason = length ? `: ${new TextDecoder().decode(new Uint8Array(rt.memory.buffer, rt.ta_wasm_run_message(), length))}` : '';
            return { error: `stopped with ${named ?? status}${reason}` };
        }
        status = rt.ta_wasm_run_step();
    }
}

// -- Backend B ---------------------------------------------------------------------------------

class SuiteRuntime extends Runtime {
    constructor(module, host) {
        super(module);
        this.host = host;
    }

    // tinyscript_host.service: the frame the runtime stopped at, answered by the NodeHost.
    service(at) {
        const memory = this.runtime.memory.buffer, fields = new Uint32Array(memory, at, 5);
        const frame = decode(new Uint8Array(memory, fields[0], fields[1]).slice());
        const answer = this.host.serviceFrame(frame);
        if (!answer) return;
        const reply = encode(answer);
        if (reply.length > fields[3]) throw new Error('reply too large');
        new Uint8Array(memory, fields[2], reply.length).set(reply);
        new Uint32Array(memory, at, 5)[4] = reply.length;
    }

    // A thrown value as an uncaught exception's text: String(value) when that runs no guest code,
    // else its name and message.
    describe(bits) {
        const exports = this.runtime;
        if (exports.ta_wasm_host_describe(bits) === 0) {
            const text = this.resultBytes();
            if (typeof text === 'string') return text;
        }
        if (exports.ta_wasm_host_error(bits) !== 0) return 'a thrown value';
        const bytes = outputBytes(exports), length = new DataView(bytes.buffer).getUint32(0, true);
        const utf16 = new TextDecoder('utf-16le');
        const name = utf16.decode(bytes.subarray(4, 4 + length)), message = utf16.decode(bytes.subarray(4 + length));
        return name || message ? `${name || 'Error'}${message ? `: ${message}` : ''}` : 'a thrown value';
    }

    translate(error) {
        if (error instanceof WebAssembly.Exception && error.is(this.runtime.exception))
            return new Error(`uncaught exception: ${this.describe(error.getArg(this.runtime.exception, 0))}`);
        return super.translate(error);
    }
}

// runtime: tinyscript-runtime.wasm and module the program's module, or runtime a linked module
// (build --target wasm without --no-link) and module null.
export async function runWASMHost(runtime, module, host) {
    const rt = new SuiteRuntime(runtime, host);
    try {
        if (module) await rt.open(module);
        else await rt.openMerged();
        const raw = rt.run('main');
        if (raw === undefined) return { result: undefined };
        const exports = rt.runtime;
        // A result in an f64 or i32 lane is a number already; a dynamic one is a value's bits.
        const bits = typeof raw === 'bigint' ? raw : exports.ta_wasm_host_box(rt.resultType('main'), Number(raw));
        exports.ta_wasm_host_keep(bits);
        for (;;) {
            const state = exports.ta_wasm_host_settled(bits);
            if (state === 0) {
                const frame = await host.next();
                if (!frame) return { error: "main's promise never settles: no host request is pending" };
                const bytes = encode(frame);
                const status = exports.ta_wasm_host_reply(copyIn(exports, bytes), bytes.length);
                if (status !== 0) return { error: `reply refused: ${STATUS[status] ?? status}` };
                try {
                    exports.ta_wasm_host_drain();
                } catch (error) {
                    throw rt.translate(error);
                }
                continue;
            }
            if (state === 2) {
                return { error: `uncaught exception: ${rt.describe(exports.ta_wasm_host_settled_value())}` };
            }
            const status = exports.ta_wasm_host_result(bits);
            return status === 0 ? { result: rt.resultBytes() } : { error: `result: ${STATUS[status] ?? status}` };
        }
    } catch (error) {
        return { error: error.message };
    }
}

// -- quickjs-wasi ------------------------------------------------------------------------------

// What quickjs-wasi lacks of the replay drivers' globals: console (each argument converted to a
// string, joined by a space, as replay-quickjs writes it), setTimeout and clearTimeout on the
// host's timers, and tinyscript:host's request, requestAsync and notify.
const PRELUDE = `
(() => {
    const call = globalThis.__suitesCall, pending = new Map();
    let next = 1;
    const write = (...values) => { call("notify", "console.write", [values.map((v) => String(v)).join(" ")]); };
    globalThis.console = { log: write, warn: write, error: write, info: write, debug: write };
    const fail = (error) => Object.assign(new Error(error.message), error);
    const request = (method, args) => {
        const [ok, value] = call("request", method, args);
        if (!ok) throw fail(value);
        return value;
    };
    const requestAsync = (method, args) => new Promise((resolve, reject) => {
        const id = next++;
        pending.set(id, { resolve, reject: (error) => reject(fail(error)) });
        call("async", method, args, id);
    });
    const notify = (method, args) => { call("notify", method, args); };
    globalThis.setTimeout = (handler, delay, ...extra) => {
        const id = next++;
        pending.set(id, { resolve: () => handler(...extra) });
        call("async", "timer.set", [Number(delay) > 0 ? Number(delay) : 0], id);
        return id;
    };
    globalThis.clearTimeout = (id) => {
        if (pending.delete(id)) call("notify", "timer.cancel", [id]);
    };
    globalThis.__suitesHost = { request, requestAsync, notify };
    globalThis.__suitesComplete = (id, thrown, value) => {
        const waiting = pending.get(id);
        pending.delete(id);
        if (waiting) (thrown ? waiting.reject : waiting.resolve)(value);
    };
})();
`;

const HOST_MODULE = 'const host = globalThis.__suitesHost;\nexport const request = host.request, requestAsync = host.requestAsync, notify = host.notify;\n';

export async function runQuickJS(wasm, modules, entry, host) {
    let vm;
    try {
        vm = await QuickJS.create({
            wasm, memoryLimit: 1024 * 1024 * 1024,
            moduleLoader: {
                normalize: (base, name) => (name.startsWith('./') ? name.slice(2) : name),
                load: (name) => {
                    if (name === 'tinyscript:host') return HOST_MODULE;
                    if (!modules.has(name)) throw new Error(`no module ${name}`);
                    return modules.get(name);
                },
            },
        });
        const bridge = vm.newFunction('__suitesCall', (kind, method, args, id) => {
            const name = vm.dump(method), values = vm.dump(args);
            if (kind && vm.dump(kind) === 'notify') { host.notify(name, values); return vm.undefined; }
            if (vm.dump(kind) === 'async') { host.requestAsync(vm.dump(id), name, values); return vm.undefined; }
            try {
                return vm.hostToHandle([true, host.request(name, values)]);
            } catch (error) {
                return vm.hostToHandle([false, host.error(error)]);
            }
        });
        vm.global.setProp('__suitesCall', bridge);
        bridge.dispose();
        vm.evalCode(PRELUDE, 'prelude.js').dispose();
        const evaluated = vm.evalCode(modules.get(entry), entry, EvalFlags.TYPE_MODULE);
        vm.executePendingJobs();
        const namespace = await settle(vm, evaluated, host);
        if (namespace.error) return namespace;
        const main = namespace.value.getProp('main');
        namespace.value.dispose();
        const returned = vm.callFunction(main, vm.undefined);
        main.dispose();
        const outcome = await settle(vm, returned, host);
        if (outcome.error) return outcome;
        const result = vm.dump(outcome.value);
        outcome.value.dispose();
        return { result };
    } catch (error) {
        return { error: `uncaught exception: ${error.message}` };
    } finally {
        try { vm?.dispose(); } catch { /* a VM that failed to start */ }
    }
}

// A QuickJS promise (or a value) settled: the host's replies delivered as they come, jobs run.
async function settle(vm, handle, host) {
    let outcome = null;
    vm.resolvePromise(handle).then((settled) => { outcome = settled; });
    for (;;) {
        vm.executePendingJobs();
        await null;
        await null;
        if (outcome) break;
        const frame = await host.next();
        if (!frame) {
            vm.executePendingJobs();
            await null;
            if (outcome) break;
            handle.dispose();
            return { error: 'the promise never settles: no host request is pending' };
        }
        const complete = vm.global.getProp('__suitesComplete');
        const value = vm.hostToHandle(frame[2]);
        vm.callFunction(complete, vm.undefined, vm.newNumber(frame[1]), frame[0] === REPLY ? vm.false : vm.true, value).dispose();
        value.dispose();
        complete.dispose();
    }
    handle.dispose();
    if (outcome.error) {
        const error = vm.dump(outcome.error);
        outcome.error.dispose();
        const text = error && typeof error === 'object' ? `${error.name ?? 'Error'}: ${error.message ?? ''}` : String(error);
        return { error: `uncaught exception: ${text}` };
    }
    return { value: outcome.value };
}
