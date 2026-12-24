// Execute the real host adapter with no Tinyscript WASM runtime build.
// --full also exercises a near-limit image (16,300 physical guest functions).
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { resolve } from 'node:path';

const binary = resolve(process.argv[2] ?? 'build/qa/ir-test');
const full = process.argv.includes('--full');
const fixtures = execFileSync(binary, [full ? '--resume-dispatch-large' : '--resume-dispatch'], { maxBuffer: 16 * 1024 * 1024 });
let vectors = 0;
for (let offset = 0; offset < fixtures.length; ++vectors) {
    assert.ok(offset + 12 <= fixtures.length, 'complete fixture header');
    const countField = fixtures.readUInt32LE(offset);
    const merged = (countField & 0x80000000) !== 0;
    const count = countField & 0x7fffffff;
    const imports = fixtures.readUInt32LE(offset + 4);
    const length = fixtures.readUInt32LE(offset + 8);
    offset += 12;
    assert.ok(length > 0 && offset + length <= fixtures.length, 'complete fixture module');
    const module = await WebAssembly.compile(fixtures.subarray(offset, offset + length));
    offset += length;
    let memory = new WebAssembly.Memory({ initial: 1 });
    let exception = new WebAssembly.Tag({ parameters: ['i64'] });
    const runtime = { memory, exception };
    for (const entry of WebAssembly.Module.imports(module)) {
        if (entry.kind === 'function') runtime[entry.name] = () => assert.fail('dispatch must never call an import');
    }
    const instance = await WebAssembly.instantiate(module, { tinyscript: runtime });
    if (merged) {
        memory = instance.exports.memory;
        exception = instance.exports.exception;
    }
    const resume = instance.exports['tinyscript.resume'];
    const view = new DataView(memory.buffer);
    const frame = 256;
    let retained = frame, throwHelper = false;
    if (count === 260) {
        // Export an imported function to obtain a typed WASM table entry. The
        // helper models just ENTER, RETURN and FRAME, not a second scheduler.
        const bridge = new Uint8Array([0,97,115,109,1,0,0,0,
            1,8,1,96,3,127,127,126,1,126,
            2,7,1,1,104,1,102,0,0, 7,5,1,1,102,0,0]);
        const helper = await WebAssembly.instantiate(bridge, { h: { f(operation, address, value) {
            if (operation === 65543) return BigInt(retained); // FRAME
            assert.ok(operation === 65536 || operation === 65539, 'ENTER or RETURN');
            assert.equal(address, 4096, 'compiled shadow frame');
            if (throwHelper) throw new WebAssembly.Exception(exception, [0xfff9000100000042n]);
            view.setBigUint64(retained + 40, 65542n, true); // ENGINE_TAIL
            return operation === 65536 ? 0x7ff8123456789abcn : value;
        } } });
        instance.exports['tinyscript.table'].set(0, helper.instance.exports.f);
        instance.exports['tinyscript.globals'](64);
        view.setUint32(64, 4096, true);
    }
    for (let index = 0; index < count; ++index) {
        if (count === 260 && index === 128) continue;
        // Cover each target, not just the first: this catches reversed label
        // depths, page transitions, and the final partially occupied page.
        const lane = index % 6;
        const bits = lane === 3 ? 0x80000000n : 0x8000000000000042n;
        view.setBigUint64(frame, bits, true);
        if (lane === 1) view.setFloat64(frame, -0, true);
        if (lane === 2) view.setFloat64(frame, -17, true);
        view.setBigUint64(frame + 48, 99n, true);
        assert.equal(resume((index + imports) | 0x80000000, frame), lane === 5 ? 1 : 0, `invoke ${index}/${count}`);
        if (lane === 5) assert.equal(view.getBigUint64(frame + 48, true), bits, 'exception bits');
        else if (lane === 1) assert.ok(Object.is(view.getFloat64(frame, true), -0), 'numeric signed zero');
        else if (lane === 2) assert.equal(view.getFloat64(frame, true), -17, 'i32 uses numeric runtime lane');
        else assert.equal(view.getBigUint64(frame, true), bits, 'raw result bits or untouched void window');
        assert.throws(() => resume(index + imports, frame), WebAssembly.RuntimeError, 'ordinary function cannot resume');
    }
    if (count === 260) {
        // The retained frame moved during a genuine tail chain: neither a
        // result nor a caught exception may be written through the old pointer.
        retained = 512;
        for (const invoke of [false, true]) {
            for (throwHelper of [false, true]) {
                new Uint8Array(memory.buffer, frame, 15 * 8).fill(0);
                view.setUint32(frame + 56, 0xffffffff, true); // no saved handler
                view.setBigUint64(retained + 48, 99n, true);
                view.setUint32(64, 4096, true);
                assert.equal(resume(128 | (invoke ? 0x80000000 : 0), frame), throwHelper ? 1 : 0);
                assert.equal(view.getBigUint64(retained + 48, true), throwHelper ? 0xfff9000100000042n :
                    invoke ? 0x7ff8123456789abcn : 0x4045000000000000n, 'relocated result/exception bits');
                assert.equal(view.getBigUint64(frame + 48, true), 0n, 'old frame not overwritten');
            }
        }
    }
    const invalid = new Set([0xffffffff, 0x7fffffff, 0x40000000 | imports, count + imports, 0x10000 | imports]);
    // These fixtures have two host entries and no cold implementations. Private
    // dispatch helpers follow them, but must never become scheduler targets.
    for (let helper = 0; helper < 3; ++helper) invalid.add(count + imports + 2 + helper);
    for (let bit = 14; bit < 31; ++bit) invalid.add((1 << bit) | imports);
    for (let index = 0; index < imports; ++index) invalid.add(index);
    for (const selector of invalid) {
        for (const flag of [0, 0x80000000]) {
            view.setBigUint64(frame + 48, 99n, true);
            assert.throws(() => resume(selector | flag, frame), WebAssembly.RuntimeError, `invalid selector ${selector | flag}`);
            assert.equal(view.getBigUint64(frame + 48, true), 99n, 'traps do not become caught guest exceptions');
        }
    }
}
assert.equal(vectors, full ? 13 : 11);
console.log(`resume-dispatch: ${vectors} emitted WASM fixtures passed${full ? ' (including 16,300 functions)' : ''}`);
