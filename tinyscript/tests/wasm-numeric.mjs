// Optional differential check. Each engine receives the same standard WASM.
// Output crosses the host boundary as integer bits to preserve signed zero
// and distinguish NaN payloads for instructions that preserve them.
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { spawnSync } from "node:child_process";

const runner = resolve(process.argv[2] ?? "build/tinyscript");
const directory = mkdtempSync(join(tmpdir(), "tinyscript-numeric-"));
const artifact = join(directory, "check.wasm");
const I32 = 127, I64 = 126, F32 = 125, F64 = 124;
const size = lane => lane === I64 || lane === F64 ? 64 : 32;
const rawLane = lane => size(lane) === 64 ? I64 : I32;
const floating = lane => lane === F32 || lane === F64;

function leb(value, signed = false) {
    const bytes = [];
    let n = BigInt(value);
    for (;;) {
        const low = Number(n & 127n);
        n >>= 7n;
        if (signed ? (n === 0n && low < 64) || (n === -1n && low >= 64) : n === 0n) return [...bytes, low];
        bytes.push(low | 128);
    }
}

function section(id, body) { return [id, ...leb(body.length), ...body]; }

function moduleBytes(parameters, result, instructions, memory = []) {
    const body = [0, ...instructions, 11];
    return Buffer.from([0,97,115,109,1,0,0,0,
        ...section(1, [1,96,parameters.length,...parameters,1,result]), ...section(3, [1,0]),
        ...memory, ...section(7, [1,4,109,97,105,110,0,0]), ...section(10, [1,...leb(body.length),...body])]);
}

function constant(lane, bits) {
    if (!floating(lane)) return [lane === I64 ? 66 : 65, ...leb(BigInt.asIntN(size(lane),bits), true)];
    const count = size(lane) / 8;
    return [lane === F32 ? 67 : 68, ...Array.from({length: count}, (_, i) => Number(bits >> BigInt(i * 8) & 255n))];
}

const intoFloat = lane => lane === F32 ? [190] : lane === F64 ? [191] : [];
const intoBits = lane => lane === F32 ? [188] : lane === F64 ? [189] : [];
const eq = lane => rawLane(lane) === I32 ? 70 : 81;

let seed = 0x7d43f917c3n;
function random() {
    seed = BigInt.asUintN(64, seed * 6364136223846793005n + 1442695040888963407n);
    return seed;
}
const edges = {
    32: [0,0x80000000,1,0x7fffff,0x800000,0x7f7fffff,0x7f800000,0x7fc00017,0x3f000000,0x3fc00000],
    64: [0n,1n<<63n,1n,0xfffffffffffffn,0x10000000000000n,0x7fefffffffffffffn,0x7ff0000000000000n,
        0x7ff8000000000017n,0x3fe0000000000000n,0x3ff8000000000000n,0x3ff0000010000000n],
};

function isNaNBits(lane, bits) {
    if (!floating(lane)) return false;
    const mask = lane === F32 ? 0x7f800000n : 0x7ff0000000000000n;
    const sign = 1n << BigInt(size(lane) - 1);
    return (bits & (sign - 1n)) > mask;
}

let checked = 0, traps = 0;
function execute(body, shouldTrap = false) {
    writeFileSync(artifact, moduleBytes([], F64, body));
    const result = spawnSync(runner, ["run", artifact], {encoding: "utf8"});
    if (shouldTrap ? result.status === 1 && result.stderr.includes("execution trapped") :
        result.status === 0 && result.stdout.trim() === "1") return;
    throw new Error(`Tinyscript result ${result.status}: ${result.stdout} ${result.stderr}`);
}

function compare(op, inputs, output, exactNaN = false) {
    const callable = inputs.flatMap((lane, i) => [32,i,...intoFloat(lane)]);
    const reference = new WebAssembly.Instance(new WebAssembly.Module(moduleBytes(
        inputs.map(rawLane), rawLane(output), [...callable,op,...intoBits(output)]))).exports.main;
    const checks = [65,1];
    let trapped = 0;
    for (let i = 0; i < 128; ++i) {
        const operands = inputs.map((lane, j) => {
            const boundary = edges[size(lane)];
            return BigInt.asUintN(size(lane), i < boundary.length ? BigInt(boundary[(i+j) % boundary.length]) : random());
        });
        const expression = [...inputs.flatMap((lane, j) => constant(lane, operands[j])), op];
        let expected;
        try {
            expected = BigInt.asUintN(size(output), BigInt(reference(...operands.map((v, j) =>
                rawLane(inputs[j]) === I64 ? v : Number(v)))));
        } catch (e) {
            if (!(e instanceof WebAssembly.RuntimeError)) throw e;
            if (trapped++ < 4) {
                execute([...expression,26,68,0,0,0,0,0,0,0,0], true);
                ++traps;
            }
            continue;
        }
        if (!exactNaN && isNaNBits(output, expected)) {
            checks.push(...expression,...expression,output === F32 ? 92 : 98);
        } else {
            checks.push(...expression,...intoBits(output),...constant(rawLane(output),expected),eq(output));
        }
        checks.push(113); // Accumulate i32.and for this instruction's cases.
        ++checked;
    }
    try { execute([...checks,183]); }
    catch (error) { throw new Error(`WASM opcode 0x${op.toString(16)}: ${error.message}`); }
}

// A store and a load can use different lane types, widths, alignments
// and offsets. Compare the resulting bits with V8, including traps.
function checkMemory() {
    const memory = section(5, [1,1,1,2]);
    const stores = [I32,I64,F32,F64,I32,I32,I64,I64,I64];
    const loads = [I32,I64,F32,F64,I32,I32,I32,I32,I64,I64,I64,I64,I64,I64];
    let results = 0, faults = 0;
    for (let store = 0; store < stores.length; ++store) {
        for (let load = 0; load < loads.length; ++load) {
            for (const at of [5,65533,131071]) {
                const lane = loads[load];
                const input = random();
                const body = [65,1,64,0,26, ...constant(I32,BigInt(at-1)),
                    ...constant(stores[store],input), 54+store,0,1,
                    ...constant(I32,BigInt(at)), 40+load,0,0,...intoBits(lane)];
                const refImage = moduleBytes([], rawLane(lane), body, memory);
                const reference = new WebAssembly.Instance(new WebAssembly.Module(refImage));
                let expected;
                try { expected = BigInt(reference.exports.main()); }
                catch (e) { if (!(e instanceof WebAssembly.RuntimeError)) throw e; }
                const check = expected === undefined ? [...body,26,65,1,183] :
                    [...body,...constant(rawLane(lane),expected),eq(lane),183];
                writeFileSync(artifact, moduleBytes([], F64, check, memory));
                const run = spawnSync(runner, ["run",artifact], {encoding:"utf8"});
                if (expected === undefined) {
                    if (run.status !== 1 || !run.stderr.includes("execution trapped"))
                        throw new Error(`expected memory trap at ${at} for ${store}/${load}`);
                    ++faults;
                } else {
                    if (run.status !== 0 || run.stdout.trim() !== "1")
                        throw new Error(`memory result at ${at} for ${store}/${load}: ${run.stdout} ${run.stderr}`);
                    ++results;
                }
            }
        }
    }
    console.log(`${results} memory results and ${faults} bounds traps matched V8 WebAssembly`);
}

function checkGlobals() {
    let count = 0;
    for (const lane of [I32,I64,F32,F64]) {
        const bits = edges[size(lane)].map(BigInt);
        for (let i = 0; i < 32; ++i) bits.push(BigInt.asUintN(size(lane),random()));
        const fields = bits.flatMap((b,i) => [lane,i % 2,...constant(lane,b),11]);
        const globals = section(6, [...leb(bits.length),...fields]);
        const body = [65,1];
        for (let i = 0; i < bits.length; ++i) {
            body.push(35,...leb(i),...intoBits(lane),...constant(rawLane(lane),bits[i]),eq(lane),113);
            if (i % 2) {
                body.push(...constant(lane,bits[0]),36,...leb(i),35,...leb(i),...intoBits(lane),
                    ...constant(rawLane(lane),bits[0]),eq(lane),113);
            }
            ++count;
        }
        const bytes = moduleBytes([],F64,[...body,183],globals);
        writeFileSync(artifact,bytes);
        const run = spawnSync(runner,["run",artifact],{encoding:"utf8"});
        if (new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports.main() !== 1 ||
            run.status !== 0 || run.stdout.trim() !== "1") throw new Error(`global lane ${lane}: ${run.stderr}`);
    }
    console.log(`${count} scalar global initializers and their reads/writes matched V8 WebAssembly`);
}

try {
    for (const [lane, comparisons, unary, binary] of [[F32,91,139,146],[F64,97,153,160]]) {
        for (let i = 0; i < 6; ++i) compare(comparisons+i, [lane,lane], I32);
        for (let i = 0; i < 7; ++i) compare(unary+i, [lane], lane, i < 2);
        for (let i = 0; i < 7; ++i) compare(binary+i, [lane,lane], lane, i === 6);
    }
    for (const [op,from,to] of [
        [168,F32,I32],[169,F32,I32],[170,F64,I32],[171,F64,I32],
        [174,F32,I64],[175,F32,I64],[176,F64,I64],[177,F64,I64],
        [178,I32,F32],[179,I32,F32],[180,I64,F32],[181,I64,F32],[182,F64,F32],
        [183,I32,F64],[184,I32,F64],[185,I64,F64],[186,I64,F64],[187,F32,F64],
        [188,F32,I32],[189,F64,I64],[190,I32,F32],[191,I64,F64],[192,I32,I32],[193,I32,I32],
    ]) compare(op,[from],to,op >= 188);
    console.log(`${checked} numeric results and ${traps} traps matched V8 WebAssembly`);
    checkMemory();
    checkGlobals();
} finally { rmSync(directory, {recursive:true, force:true}); }
