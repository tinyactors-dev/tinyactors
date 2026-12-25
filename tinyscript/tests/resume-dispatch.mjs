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
    assert.ok(offset + 24 <= fixtures.length, 'complete fixture header');
    const countField = fixtures.readUInt32LE(offset);
    const merged = (countField & 0x80000000) !== 0;
    const count = countField & 0x7fffffff;
    const imports = fixtures.readUInt32LE(offset + 4);
    const enter = fixtures.readUInt32LE(offset + 8);
    const complete = fixtures.readUInt32LE(offset + 12);
    const retainedFrame = fixtures.readUInt32LE(offset + 16);
    const length = fixtures.readUInt32LE(offset + 20);
    offset += 24;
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
    const continuations = WebAssembly.Module.customSections(module, 'tinyscript.continuations');
    // Merge consumes host-only metadata; the unmerged engine image retains it.
    assert.equal(continuations.length, count === 260 && !merged ? 1 : 0,
        'only unmerged language continuations have saved-body metadata');
    if (continuations.length) {
        const section = new Uint8Array(continuations[0]);
        let cursor = 0;
        const unsigned = () => {
            let value = 0, shift = 0, byte;
            do {
                assert.ok(cursor < section.length && shift < 35, 'complete continuation integer');
                byte = section[cursor++];
                value += (byte & 127) * 2 ** shift;
                shift += 7;
            } while (byte & 128);
            return value;
        };
        assert.equal(section[cursor++], 3, 'engine-only continuation format');
        unsigned(); // Guest table size.
        assert.equal(unsigned(), 1, 'no saved synchronous bodies');
        assert.equal(unsigned(), imports + 128, 'the async body is the only saved target');
        assert.equal(unsigned(), 11, 'header and one operand slot, with no outgoing call window');
    }
    const resume = instance.exports['tinyscript.resume'];
    const view = new DataView(memory.buffer);
    const frame = 256;
    let retained = frame, throwHelper = false;
    if (count === 260) {
        // The only helper operations are language-continuation entry, completion
        // and retained-frame lookup. Ordinary calls never cross this bridge.
        const bridge = new Uint8Array([0,97,115,109,1,0,0,0,
            1,8,1,96,3,127,127,126,1,126,
            2,7,1,1,104,1,102,0,0, 7,5,1,1,102,0,0]);
        const helper = await WebAssembly.instantiate(bridge, { h: { f(operation, address, value) {
            if (operation === retainedFrame) return BigInt(retained);
            assert.ok(operation === enter || operation === complete, 'language entry or completion only');
            assert.equal(address, 4096, 'compiled shadow frame');
            if (throwHelper) throw new WebAssembly.Exception(exception, [0xfff9000100000042n]);
            view.setBigUint64(retained + 40, BigInt(complete), true);
            return operation === enter ? 0x7ff8123456789abcn : value;
        } } });
        instance.exports['tinyscript.table'].set(0, helper.instance.exports.f);
        instance.exports['tinyscript.globals'](64);
        view.setUint32(64, 4096, true);
        view.setUint32(68, memory.buffer.byteLength, true);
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
        // The retained language frame may move, but ordinary synchronous calls
        // have no saved activation or scheduler call protocol.
        retained = 512;
        for (const invoke of [false, true]) {
            for (throwHelper of [false, true]) {
                new Uint8Array(memory.buffer, frame, 11 * 8).fill(0);
                view.setUint32(frame + 56, 0xffffffff, true); // No saved handler.
                view.setBigUint64(retained + 48, 99n, true);
                view.setUint32(64, 4096, true);
                assert.equal(resume((imports + 128) | (invoke ? 0x80000000 : 0), frame), throwHelper ? 1 : 0);
                assert.equal(view.getBigUint64(retained + 48, true), throwHelper ? 0xfff9000100000042n :
                    invoke ? 0x7ff8123456789abcn : 0x4045000000000000n, 'relocated result/exception bits');
                assert.equal(view.getBigUint64(frame + 48, true), 0n, 'old frame not overwritten');
                assert.equal(view.getUint32(64, true), 4096, 'engine entry restores the shadow pointer');
            }
        }
    }
    const invalid = new Set([0xffffffff, 0x7fffffff, 0x40000000 | imports, count + imports, 0x10000 | imports]);
    // These fixtures have two host entries. Private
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
