// Member reads, computed reads, method calls and calls of values, in functions the tree lowering takes.
function field(o) { return o.a; }
function nested(o) { return o.b.c; }
function computed(o, k) { return o[k]; }
function index(a) { return a[1]; }
function method(o) { return o.get(2); }
function chained(o) { return o.self().get(3); }
function callValue(f) { return f(4, 5); }
function length(a) { return a.length; }
function receiver(o) { return o.who(); }

export function main() {
    const o = { a: 1, b: { c: 2 }, get(x) { return x * 10; }, self() { return this; }, who() { return this.a; } };
    if (field(o) !== 1) return 1;
    if (nested(o) !== 2) return 2;
    if (computed(o, "a") !== 1) return 3;
    if (index([5, 6]) !== 6) return 4;
    if (method(o) !== 20) return 5;
    if (chained(o) !== 30) return 6;
    if (callValue((x, y) => x + y) !== 9) return 7;
    if (length([1, 2, 3]) !== 3) return 8;
    if (receiver(o) !== 1) return 9;
    return 0;
}
