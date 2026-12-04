function identity(key) { return key; }

export function main() {
    const same = Object.is;
    if (same.name !== 'is' || same.length !== 2 || same !== Object.is) return 1;
    if (!same() || !same(undefined) || same(null) || same(undefined, null)) return 2;
    if (!Object.is(NaN, 0 / 0) || same(-0, 0) || !same(-0, -0) || same(NaN, -Infinity)) return 3;
    if (!same('abc', 'ab' + 'c') || !same(0x100000000n, 4294967296n) || same(0n, 0)) return 4;
    const queue = [];
    const key = Symbol('key');
    if (!Reflect.apply(same, queue, [queue, queue]) || same(queue, []) || same(key, Symbol('key'))) return 5;
    if (!same(key, key) || !same(Symbol.for('k'), Symbol.for('k')) || same({}, {})) return 6;
    if (!same(identity, identity) || !same('a'.repeat, 'b'.repeat) || same(same, identity)) return 7;
    const object = {valueOf: identity};
    if (same(object, 0) || !same(object, object)) return 8;
    const extra = [];
    if (!same(1, 1, extra.push(9)) || extra.length !== 1) return 9;
    return 0;
}
