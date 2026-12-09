// Functions compiled at run time (tests/embedding/compiler.c, runtime_compiler).
import { compile } from "tinyscript:compiler";

// The collector treats every number as a possible handle, and the program's initialized flags are
// 1: an object made first takes handle 1, so the compiled function's handle is never pinned by them.
let anchor: unknown = [7];
let kept: unknown = undefined;

// Compiles a function and keeps it: a session that holds it holds its compiled code.
export function make(seed: number): number {
    kept = compile("a, b", "return a * 10 + b;");
    const call = kept as (a: number, b: number) => number;
    return call(seed, 2);
}

// The same source again while the first function lives: one entry, two functions.
export function again(seed: number): number {
    const call = compile("a, b", "return a * 10 + b;") as (a: number, b: number) => number;
    return call(seed, 3);
}

// Drops the function the session kept, for numbers whose low 32 bits are the first compiled
// source's literal references (its range starts at 0x60000000): a number retains no code.
export function drop(seed: number): number {
    const numbers: number[] = [];
    for (let i = 0; i < 64; i++) numbers.push(2 + (0x60000000 + 8 * i) * Math.pow(2, -51));
    kept = numbers;
    return seed;
}

// Keeps only what compiled code made: a literal string, and an object with its literal keys (one
// short, one past four units, which borrows the image's text).
export function keepText(seed: number): number {
    kept = compile("", "return ['a literal of compiled code', {ab: 1, 'a longer key': 2}];")();
    return seed;
}

// What keepText kept, read after a collection: the session kept the code whose literals it holds.
export function readText(seed: number): number {
    const [text, object] = kept as [string, object];
    return text === "a literal of compiled code" && Object.keys(object).join() === "ab,a longer key" ? seed : 0;
}

// Compiled code that reads the realm's built-ins, makes an object with a literal key, returns a
// literal string, throws, and calls back into the program.
export function mixed(seed: number): number {
    const label = compile("x", "const o = {total: x + 1}; return o.total + ':' + 'units';") as (x: number) => string;
    const text = label(seed);
    const thrower = compile("", "throw new RangeError('compiled');") as () => void;
    let caught = 0;
    try { thrower(); } catch (error) { caught = (error as Error).message === "compiled" ? 1 : 0; }
    const caller = compile("f, v", "return f(v) + 1;") as (f: (v: number) => number, v: number) => number;
    const back = caller((v: number) => v * 2, seed);
    const builtins = compile("x", "return Math.max(x, 3) + String(x * 10).length + [x, x].join('-').length;") as (x: number) => number;
    return (text === (seed + 1) + ":units" ? 1 : 0) + caught * 10 + back * 100 + builtins(seed) * 10000;
}

export function holds(seed: number): number {
    return kept === undefined && anchor !== undefined ? seed : seed + 1000;
}

// A body that does not parse throws a SyntaxError the program can catch, and so do parameters and a
// body that parse only together (CreateDynamicFunction parses each alone).
export function invalid(seed: number): number {
    const parts = ["x", "return x +;", "", "}; {", "a) { return a * 2; }; function z(b", "return 0;"];
    let refused = 0;
    for (let i = 0; i < parts.length; i += 2)
        try { compile(parts[i], parts[i + 1]); } catch (error) { if (error instanceof SyntaxError) refused++; }
    return refused === parts.length / 2 ? seed : refused;
}

// A body that needs what a linked image cannot have ends the run with UNSUPPORTED.
export function imports(seed: number): number {
    compile("", "return import('./orders.js');");
    return seed;
}

// A compile is charged before it starts: with less fuel than it costs it pauses before taking its
// operands, and the next run compiles it, spent when the cost is above that run's fuel too.
export function paced(seed: number): number {
    const triple = compile("x", "return x * 3;") as (x: number) => number;
    return triple(seed);
}

// A source above 256 KiB of UTF-16 compiles in a workspace sized for it.
export function huge(seed: number): number {
    const five = compile(" ".repeat(140000), "return 5;") as () => number;
    return five();
}

// A library body that constructs (JSON.stringify's TypeError) prepares, and reads the program's
// literal keys on the linked frame.
export function stringify(seed: number): number {
    const text = compile("value, replacer, space", "return JSON.stringify(value, replacer, space);") as
        (value: unknown, replacer: unknown, space: unknown) => string;
    return text({total: seed}, null, 0) === '{"total":' + seed + '}' ? seed : 0;
}

// A run that ends with what compiled code threw, uncaught. It stands where a trap stood: no trap
// remains that compiled code can reach, and LIMIT (frames past the limit) ends the realm by design,
// so it cannot show that the realm goes on.
export function throwing(seed: number): number {
    const thrower = compile("", "null.boom;") as () => unknown;
    thrower();
    return seed;
}

// Past the end of the literal range (the test moves the cache's next base there), a compile is refused.
export function spent(seed: number): number {
    compile("", "return 'range spent';");
    return seed;
}

// A function past the calling convention's parameters: a limit no larger workspace lifts.
export function wide(seed: number): number {
    const names: string[] = [];
    for (let i = 0; i < 40; i++) names.push("p" + i);
    compile(names.join(", "), "return p0;");
    return seed;
}
