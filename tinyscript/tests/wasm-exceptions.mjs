// Feed the same image to V8 and to Tinyscript, including invalid handlers.
// main wraps an internal i32 result as f64 for the numeric CLI ABI.
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { spawnSync } from 'node:child_process';
import assert from 'node:assert/strict';

const runner = resolve(process.argv[2] ?? 'build/tinyscript');
const temp = mkdtempSync(join(tmpdir(), 'tinyscript-exceptions-'));
const file = join(temp, 'probe.wasm');
const i32 = 0x7f, voidType = 0x40, end = 11;
const block = result => [2, result];
const throwTag = tag => [8, tag];
const typed = (tag, depth = 0) => [0, tag, depth];
const any = (depth = 0) => [2, depth];
const table = (...clauses) => [31, voidType, clauses.length, ...clauses.flat()];
const integer = n => [65, n]; // test constants fit a single signed LEB
const call = n => [16, n];
function size(n) { return n < 128 ? [n] : [(n & 127) | 128, ...size(n >>> 7)]; }
function section(id, body) { return [id, ...size(body.length), ...body]; }

function image(entry, helpers, tags) {
    const bodies = [[...call(1), 183], entry, ...helpers];
    return Buffer.from([0,97,115,109,1,0,0,0,
        ...section(1, [5,96,0,1,124,96,0,1,i32,96,1,i32,0,96,0,0,96,2,i32,i32,0]),
        ...section(3, [bodies.length, 0, ...bodies.slice(1).map(() => 1)]),
        ...section(13, [tags.length, ...tags.flatMap(t => [0,t])]),
        ...section(7, [1,4,109,97,105,110,0,0]),
        ...section(10, [bodies.length, ...bodies.flatMap(body => [...size(body.length + 2), 0,...body,end])])]);
}

let checks = 0;
function check(name, entry, helpers = [], tags = [2,2,3], expected = 'result') {
    const bytes = image(entry, helpers, tags);
    const valid = WebAssembly.validate(bytes);
    assert.equal(valid, expected !== 'invalid', name + ' reference validation');
    writeFileSync(file, bytes);
    const run = spawnSync(runner, ['run',file], {encoding:'utf8'});
    if (expected === 'result') {
        const value = new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports.main();
        assert.equal(run.status, 0, name + ': ' + run.stderr);
        assert.equal(Number(run.stdout.trim()), value, name);
    } else {
        if (valid) assert.throws(() => new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports.main(),
            expected === 'trap' ? WebAssembly.RuntimeError : WebAssembly.Exception);
        assert.equal(run.status, 1, name);
        assert.match(run.stderr, expected === 'invalid' ? /invalid or unsupported WebAssembly/ :
            expected === 'trap' ? /execution trapped/ : /uncaught exception/, name);
    }
    ++checks;
}

// The handler result is either the payload or, upon normal completion, 5.
function handled(body, ...clauses) {
    return [...block(i32),...table(...clauses),...body,end,...integer(5),end];
}
try {
    for (let depth = 0; depth < 16; ++depth) {
        const helpers = Array.from({length:depth}, (_, i) =>
            i === depth-1 ? [...integer(23),...throwTag(0)] : [...integer(11),...call(i+3),106]);
        const body = depth ? [...call(2),26] : [...integer(23),...throwTag(0)];
        check('cross-frame depth ' + depth, [...integer(9),...handled(body,typed(0)),106],helpers);
    }
    check('normal path',handled([],typed(0)));
    check('catch to function label',[...table(typed(0)),...integer(47),...throwTag(0),end,...integer(9)]);
    // Matching the outer block skips the addition at the inner destination.
    for (const clauses of [[typed(0),typed(0,1)],[typed(0,1),typed(0)],[typed(1),typed(0,1)]]) {
        check('clause priority ' + JSON.stringify(clauses),
            [...block(i32),...handled([...integer(7),...throwTag(0)],...clauses),...integer(12),106,end]);
    }
    for (const inner of [0,1]) {
        const nested = handled([...integer(8),...throwTag(0)],typed(inner));
        check('nested region ' + inner, handled([...nested,...integer(4),106,...throwTag(0)],typed(0)));
    }
    for (const [tag, params] of [[0,[]],[1,[...integer(8)]],[2,[...integer(9),...integer(11)]]]) {
        check('catch_all discards payload ' + tag,
            [...block(voidType),...table(any()),...params,...throwTag(tag),end,end,...integer(31)],[],[3,2,4]);
    }
    check('empty tag handler',[...block(voidType),...table(typed(2)),...throwTag(2),end,end,...integer(29)]);
    check('unmatched exception',handled([...integer(1),...throwTag(1)],typed(0)),[],undefined,'uncaught');
    check('raw trap bypasses handler',handled([0],typed(0)),[],undefined,'trap');
    check('invalid destination',handled([],typed(0,3)),[],undefined,'invalid');
    check('invalid tag',handled([],typed(3)),[],undefined,'invalid');
    check('invalid payload lane',handled([],typed(2)),[],undefined,'invalid');
    check('invalid catch_all target',handled([],any()),[],undefined,'invalid');
    check('invalid thrown operands',handled(throwTag(0),typed(0)),[],undefined,'invalid');
    check('invalid tag result type',integer(3),[],[0],'invalid');
    const jump = (labels, fallback) => [14,...size(labels.length),...labels,...size(fallback)];
    for (const selector of [0,1,2,7,-1]) {
        // The middle constant must survive a branch to the inner block and
        // disappear on a branch to the outer block or function.
        check('table with typed labels ' + selector, [
            ...block(i32),...integer(3),...block(i32),...integer(5),...integer(11),
            ...integer(selector & 127),...jump([0,1],2),end,106,end,...integer(1),106
        ]);
    }
    check('empty branch table', [...integer(23),...integer(0),...jump([],0)]);
    check('large table', [...integer(32),...integer(7),...jump(Array(140).fill(0),0)]);
    check('branch table in two handler regions', [
        ...handled([...block(voidType),...integer(0),...jump([0],0),end,...integer(3),...throwTag(0)],typed(0)),
        ...handled([...block(voidType),...integer(1),...jump([0],0),end,...integer(6),...throwTag(0)],typed(0)),106
    ]);
    check('mixed label arity', [...block(voidType),...integer(0),...jump([0],1),end,...integer(3)],[],[],'invalid');
    check('mixed label lane', [...block(0x7e),...integer(0),...jump([0],1),end,26,...integer(3)],[],[],'invalid');
    check('invalid branch table fallthrough', [...integer(3),...integer(0),...jump([],1)],[],[],'invalid');
    console.log(checks + ' exception, branch and validation cases matched V8');
} finally { rmSync(temp,{recursive:true,force:true}); }
