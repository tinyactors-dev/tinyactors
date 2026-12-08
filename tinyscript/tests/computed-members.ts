// Built-ins reached through computed keys, whose object arguments convert in guest code
// (tests/embedding/compiler.c, computed_members): the members run in the built-ins' bytecode, with
// or without a compile cache, and compile nothing at run time.
const text = { toString() { return "b"; } };
const count = { valueOf() { return 2; } };

// String.prototype.concat through a computed key, with an object whose toString is guest code.
export function concatenated(seed: number): number {
    const key = "con" + "cat";
    return ("a" as any)[key](text) === "ab" ? seed : 0;
}

// Array.prototype.indexOf through a computed key, on an array-like whose length is guest code.
export function searched(seed: number): number {
    const key = "index" + "Of";
    const list = { length: count, 0: 5, 1: 7 };
    return (Array.prototype as any)[key].call(list, 7) === 1 ? seed : 0;
}

// A member the program names, and its neighbour through a computed key.
export function padded(seed: number): number {
    const key = "pad" + "Start";
    return "a".padEnd(count as any, "y") === "ay" && ("a" as any)[key](count, "x") === "xa" ? seed : 0;
}

// The same member with primitives only: the native answers.
export function primitive(seed: number): number {
    const key = "con" + "cat";
    return ("a" as any)[key]("c") === "ac" ? seed : 0;
}

// More members through computed keys, each with an object argument whose conversion is guest code.
const numberKey = "Num" + "ber", stringKey = "Str" + "ing", mathKey = "Ma" + "th";

export function fromCodes(seed: number): number {
    return (globalThis as any)[stringKey]["from" + "CharCode"](count, 72) === "\u0002H" ? seed : 0;
}

export function raw(seed: number): number {
    return (globalThis as any)[stringKey]["ra" + "w"]({ raw: ["a", "c"] }, text) === "abc" ? seed : 0;
}

export function largest(seed: number): number {
    return (globalThis as any)[mathKey]["ma" + "x"](1, count) === 2 ? seed : 0;
}

export function converted(seed: number): number {
    return (globalThis as any)[numberKey](count) === 2 && (globalThis as any)[stringKey](text) === "b" ? seed : 0;
}

export function fixed(seed: number): number {
    return (1.25 as any)["to" + "Fixed"](count) === "1.25" ? seed : 0;
}

export function split(seed: number): number {
    return ("a-b" as any)["spl" + "it"]({ toString() { return "-"; } }).join() === "a,b" ? seed : 0;
}

export function replaced(seed: number): number {
    return ("abc" as any)["rep" + "lace"](text, (found: string, at: number) => found + at) === "ab1c" ? seed : 0;
}

export function flattened(seed: number): number {
    return ([1, 2] as any)["flat" + "Map"]((value: number) => [value, value]).length === 4 ? seed : 0;
}

export function localized(seed: number): number {
    return ([1, { toLocaleString() { return "x"; } }] as any)["toLocale" + "String"]() === "1,x" ? seed : 0;
}

export function sliced(seed: number): number {
    return ("abcd" as any)["sli" + "ce"](count, { valueOf() { return 3; } }) === "c" ? seed : 0;
}
