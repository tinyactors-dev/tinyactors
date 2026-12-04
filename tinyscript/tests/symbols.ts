function typeOf(value: unknown) { return typeof value; }
function description(value: symbol) { return value.description; }
function display(value: unknown) { return String(value); }
export function main() {
    const a = Symbol("ready");
    const b = Symbol("ready");
    if (a === b || a !== a || !a || typeof a !== "symbol" || typeOf(a) !== "symbol") return 1;
    if (description(a) !== "ready" || Symbol().description !== undefined || Symbol("").description !== "") return 2;
    if (display(a) !== "Symbol(ready)" || String(Symbol()) !== "Symbol()" || String(Symbol("")) !== "Symbol()") return 3;
    const c = Symbol.for("ready");
    if (c === a || c !== Symbol.for("rea" + "dy") || Symbol.keyFor(c) !== "ready" || Symbol.keyFor(b) !== undefined) return 4;
    if (Symbol.for() !== Symbol.for("undefined") || Symbol.for(123) !== Symbol.for("123")) return 5;
    const key = Symbol.iterator;
    if (key !== Symbol.iterator || key === Symbol.asyncIterator || key === Symbol.for("Symbol.iterator")) return 6;
    if (key.description !== "Symbol.iterator" || String(key) !== "Symbol(Symbol.iterator)" || Symbol.keyFor(key) !== undefined) return 7;
    const m = new Map(); m.set(a, 1); m.set(b, 2); m.set(key, 3); m.set(c, 4);
    if (m.size !== 4 || m.get(Symbol("ready")) !== undefined || m.get(Symbol.for("ready")) !== 4 || m.get(key) !== 3) return 8;
    const keys = new Set([a,b,a,c,key,key]);
    if (keys.size !== 4 || !keys.has(key) || !keys.has(a) || keys.delete(Symbol("ready"))) return 9;
    if ((a || b) !== a || (a && b) !== b || typeof Symbol !== "function") return 10;
    const parts = [1]; const label = Symbol(parts, parts.push(2));
    if (String(label) !== "Symbol(1,2)" || Symbol.for(["a","b"]) !== Symbol.for("a,b")) return 11;
    const unicode = Symbol.for("a\u0000\ud800"); if (Symbol.keyFor(unicode) !== "a\u0000\ud800") return 12;
    const touched = [0];
    if (key.valueOf(touched.push(1)) !== key || key.toString(touched.push(2)) !== "Symbol(Symbol.iterator)" || touched.length !== 3) return 13;
    return 0;
}
