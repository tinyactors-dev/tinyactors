// Built-ins reached through computed keys in a program that names none of them (tests/embedding/compiler.c,
// library_image): with a compile cache, the library image's wider visitor converts their object
// arguments on guest frames (d-linked-images); without one the native answers, as it did.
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

// The same member with primitives only: the native answers, and no library image is compiled.
export function primitive(seed: number): number {
    const key = "con" + "cat";
    return ("a" as any)[key]("c") === "ac" ? seed : 0;
}
