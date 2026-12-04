export function main() {
    const symbol = Symbol.iterator;
    const array = [1, 2];
    const map = new Map([[1, 2]]);
    const set = new Set([3]);
    const text = "😀z";
    if (array[symbol] !== array.values || map[symbol] !== map.entries || set[symbol] !== set.keys || set.keys !== set.values) return 1;
    if (text[symbol] !== String.prototype[symbol] || text[symbol].name !== "[Symbol.iterator]") return 2;
    const stringIterator = String.prototype[symbol].call(text);
    if (stringIterator.next().value !== "😀" || stringIterator.next().value !== "z" || !stringIterator.next().done) return 3;
    if (String.prototype[symbol].call(42).next().value !== "4") return 4;
    try { String.prototype[symbol].call(null); return 5; } catch (e) { if (!(e instanceof TypeError)) return 6; }
    const a = array.values(), b = array.entries(), m = map.values(), k = set.entries();
    const ap = Object.getPrototypeOf(a), mp = Object.getPrototypeOf(m), sp = Object.getPrototypeOf(k);
    const base = Object.getPrototypeOf(ap);
    if (Object.getPrototypeOf(b) !== ap || ap === mp || mp === sp || ap === sp) return 7;
    if (Object.getPrototypeOf(mp) !== base || Object.getPrototypeOf(sp) !== base || Object.getPrototypeOf(Object.getPrototypeOf(stringIterator)) !== base) return 8;
    if (a[symbol]() !== a || b[symbol] !== m[symbol] || base[symbol].call(null) !== null) return 9;
    if (ap.next !== b.next || Object.hasOwn(a, "next") || Object.keys(ap).length !== 0) return 10;
    const desc = Object.getOwnPropertyDescriptor(ap, "next");
    if (!desc.configurable || !desc.writable || desc.enumerable || desc.value.name !== "next") return 11;
    const tag = Object.getOwnPropertyDescriptor(mp, Symbol.toStringTag);
    if (tag.writable || tag.enumerable || !tag.configurable || tag.value !== "Map Iterator") return 12;
    if (Object.prototype.toString.call(m) !== "[object Map Iterator]") return 13;
    a.next = function() { return {value: 99, done: true}; };
    if (a.next().value !== 99 || b.next().value[0] !== 0) return 14;
    if (!Reflect.deleteProperty(a, "next") || a.next().value !== 1) return 15;
    ap.next = function() { return {done: true}; };
    if (!a.next().done || !b.next().done || new AggregateError(array).errors.length !== 0) return 16;
    if (!Reflect.deleteProperty(ap, "next") || a.next !== undefined) return 17;
    ap.next = desc.value;
    if (a.next().value !== 2) return 18;
    const stringMethod = String.prototype[symbol];
    if (!Reflect.deleteProperty(String.prototype, symbol) || text[symbol] !== undefined) return 19;
    try { new AggregateError(text); return 20; } catch (e) { if (!(e instanceof TypeError)) return 21; }
    String.prototype[symbol] = stringMethod;
    if (new AggregateError(text).errors[0] !== "😀") return 22;
    const iteratorMethod = base[symbol];
    if (!Reflect.deleteProperty(base, symbol) || a[symbol] !== undefined) return 23;
    try { new AggregateError(a); return 24; } catch (e) { if (!(e instanceof TypeError)) return 25; }
    base[symbol] = iteratorMethod;
    return 0;
}
