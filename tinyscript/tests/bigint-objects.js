// BigInt(object) reads the object's primitive text and refuses it with a SyntaxError; a BigInt where Date
// reads a number (ToNumber) is a TypeError.
const out = [];
for (const v of [{}, function f() {}, new Map(), new Set(), [1], [], new Date(1670139203496), Math.max, new WeakMap(), [1].values(), "12", true]) {
    try { out.push(String(BigInt(v))); } catch (e) { out.push(e.name); }
}
for (const make of [() => new Date(5n), () => Date.UTC(2020, 1n), () => new Date(0).setTime(1n), () => new Date(2020, 0, 1n)]) {
    try { make(); out.push("ok"); } catch (e) { out.push(e.name); }
}
console.log(out.join(" "));
