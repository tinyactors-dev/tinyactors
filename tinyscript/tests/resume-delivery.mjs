// Run the emitter's actual constant-time delivery block in ordinary WASM modules.
// No Tinyscript WASM runtime is needed: ir-test supplies the executable fixtures.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { resolve } from 'node:path';

const binary = resolve(process.argv[2] ?? 'build/qa/ir-test');
const fixtures = execFileSync(binary, ['--resume-delivery']);
let count = 0;
for (let offset = 0; offset < fixtures.length; ++count) {
    assert.ok(offset + 4 <= fixtures.length, 'complete fixture length');
    const length = fixtures.readUInt32LE(offset);
    offset += 4;
    assert.ok(length > 0 && offset + length <= fixtures.length, 'complete fixture module');
    const { instance } = await WebAssembly.instantiate(fixtures.subarray(offset, offset + length));
    assert.equal(instance.exports.main(), 1, `delivery vector ${count}: destination, bits, and adjacent slots`);
    offset += length;
}
assert.equal(count, 24, 'all value, throw, void, and relocated-frame vectors ran');
console.log(`resume-delivery: ${count} emitted WASM fixtures passed`);
