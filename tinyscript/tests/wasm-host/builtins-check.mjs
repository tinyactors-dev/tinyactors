// The engine-builtins ladder case also checks image separation and the private boundary.
import assert from 'node:assert/strict';
import { Runtime } from './host.mjs';

export async function checkBuiltins(runtime) {
    const result = runtime.call('main');
    assert.deepEqual(result.mapped, [12, 23, 34]);
    assert.deepEqual(result.asynchronous, [10, 21, 32]);
    assert.equal(result.caught, 'payment-declined');
    assert.deepEqual(result.assigned, { total: 44 });

    const exports = runtime.runtime;
    const bytes = new Uint8Array(exports.memory.buffer, exports.ta_wasm_host_builtins_image(), exports.ta_wasm_host_builtins_length()).slice();
    const builtins = await WebAssembly.compile(bytes);
    for (const name of ['tinyscript.bc', 'tinyscript.bc-positions'])
        assert.equal(WebAssembly.Module.customSections(builtins, name).length, 0, `built-ins contain ${name}`);
    assert.equal(typeof runtime.builtins['tinyscript.resume'], 'function');
    assert.equal(exports.arr_kind, undefined, 'private intrinsic leaked under its guest import name');
    assert.throws(() => exports['tinyscript.private.arr_kind'](0n), WebAssembly.RuntimeError,
        'a private intrinsic accepted a call outside the built-ins');
    const untrusted = await Runtime.load(runtime.module);
    await assert.rejects(untrusted.open(bytes), /ta_wasm_host_open: INVALID/, 'a guest imported private intrinsics');

    // Removing the engine entry must break a built-in call, not fall back to an interpreter.
    const slot = exports.ta_wasm_host_builtins_resume_slot();
    exports.__indirect_function_table.set(slot, null);
    assert.throws(() => runtime.call('main'), WebAssembly.RuntimeError, 'a built-in bypassed its compiled entry');
}
