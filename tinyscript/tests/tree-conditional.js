// condition ? a : b whose arms differ in type: an object, a function, an array or a call with no
// value against undefined, null or a string, each arm boxed; an arm that throws; and a conditional
// as a statement whose arms have no value. Each in a function the tree lowering takes.
function noop() {}
function fail(message) { throw new Error(message); }
function label(type) { return type === 0 ? "platform" : type === 1 ? "internal" : "external"; }
function named(name) { return typeof name === "number" ? "event " + name : name; }

export function main() {
    let n = 0;
    const order = n > 0 ? { id: 1 } : undefined;
    if (order !== undefined) return 1;
    const handler = n > 0 ? noop : null;
    if (handler !== null) return 2;
    const items = n === 0 ? [1, 2] : "none";
    if (items.length !== 2 || items[1] !== 2) return 3;
    const result = n === 0 ? noop() : 4;
    if (result !== undefined) return 4;
    n === 0 ? noop() : noop();
    n === 0 ? n++ : n--;
    if (n !== 1) return 5;
    const size = n > 0 ? "large" : fail("small");
    if (size !== "large") return 6;
    const list = n > 5 ? fail("never") : [n];
    if (list[0] !== 1) return 7;
    let message = "";
    try { message = n > 0 ? fail("refused") : "kept"; } catch (error) { message = error.message; }
    if (message !== "refused") return 8;
    if (label(0) !== "platform" || label(1) !== "internal" || label(7) !== "external") return 9;
    if (named(3) !== "event 3" || named("checkout") !== "checkout") return 10;
    return 0;
}
