function swapped() { return "replacement"; }
export function main() {
    const root = Object.prototype, tag = root.toString, ancestry = root.isPrototypeOf;
    const array = [], map = new Map(), result = [1].values().next(), record = Object.create(null);
    if (Reflect.apply(tag, undefined, []) !== '[object Undefined]' || Reflect.apply(tag, null, []) !== '[object Null]') return 1;
    if (Reflect.apply(tag, 1n, []) !== '[object BigInt]' || Reflect.apply(tag, true, []) !== '[object Boolean]') return 2;
    if (Reflect.apply(tag, root.hasOwnProperty, []) !== '[object Function]' || Reflect.apply(tag, array, []) !== '[object Array]') return 3;
    if (map.toString() !== '[object Map]' || result.toString() !== '[object Object]') return 4;
    if (!root.isPrototypeOf(map) || !root.isPrototypeOf(array) || root.isPrototypeOf(record)) return 5;
    if (!Array.prototype.isPrototypeOf(array) || array.isPrototypeOf(array) || Array.prototype.isPrototypeOf(result)) return 6;
    if (root.isPrototypeOf(1) || Reflect.apply(ancestry, null, [1]) || Reflect.apply(ancestry, 1n, [map])) return 7;
    try { Reflect.apply(ancestry, undefined, [array]); return 8; } catch(e) { if (e.name !== 'TypeError') return 9; }
    if (map.valueOf() !== map || array.valueOf() !== array || Reflect.apply(root.valueOf, result, []) !== result) return 10;
    array[Symbol.toStringTag] = '🪲';
    if (Reflect.apply(tag, array, []) !== '[object 🪲]') return 11;
    array[Symbol.toStringTag] = 9;
    if (Reflect.apply(tag, array, []) !== '[object Array]') return 12;
    root[Symbol.toStringTag] = 'custom';
    if (Reflect.apply(tag, true, []) !== '[object custom]' || map.toString() !== '[object Map]') return 13;
    if (Reflect.apply(tag, record, []) !== '[object Object]') return 14;
    root[Symbol.toStringTag] = undefined;
    root.isPrototypeOf = swapped;
    const saw = 'x'.isPrototypeOf(null);
    root.isPrototypeOf = ancestry;
    return saw === 'replacement' && !'x'.isPrototypeOf(null) ? 0 : 15;
}
