function Point(x, y) { this.x = x; this.y = y; return 42; }
function Replacement(x) { this.discarded = 1; return {value: x}; }
function Empty() {}
function Factory() { return Point; }
function makeCounter(start) {
    return function Counter(step) { this.count = start + step; };
}
function getPoint() { return Point; }
export function main() {
    Point.prototype.kind = "point";
    const p = new Point(2, 4);
    if (p.x !== 2 || p.y !== 4 || p.kind !== "point" || Object.getPrototypeOf(p) !== Point.prototype) return 1;
    const a = {C: Point, key: "C"};
    if (new a.C(8, 9).x !== 8 || new a[a.key](5, 6).y !== 6) return 2;
    if (new (getPoint())(9, 3).x !== 9) return 3;
    if (new Replacement(23).value !== 23 || Object.hasOwn(new Replacement, "discarded")) return 4;
    if (Object.getPrototypeOf(new Empty) !== Empty.prototype || (new Point).x !== undefined) return 5;
    const alias = Array;
    if (!Array.isArray(new alias(3)) || (new alias(10, 20))[1] !== 20) return 6;
    let ran = 0;
    const tick = () => { ran = ran + 1; return 1; };
    const invalid = {C: undefined};
    try { new invalid.C(tick()); return 7; } catch (e) { if (e.name !== "TypeError" || ran !== 1) return 8; }
    try { new tick(tick()); return 9; } catch (e) { if (e.name !== "TypeError" || ran !== 2) return 10; }
    try { new (Number.isFinite)(tick()); return 11; } catch (e) { if (e.name !== "TypeError" || ran !== 3) return 12; }
    Point.prototype = 42;
    if (Object.getPrototypeOf(new Point) !== Object.prototype) return 13;
    globalThis.Array = Replacement;
    if (new Array(71).value !== 71 || (new alias(2)).length !== 2) return 14;
    globalThis.Array = alias;
    const Counter = makeCounter(30);
    if (new Counter(2).count !== 32 || !Counter.prototype.isPrototypeOf(new Counter(1))) return 15;
    if (new new Factory()(11, 12).y !== 12) return 16;
    const previous = Empty.prototype;
    const replacement = {newer: true};
    const switchPrototype = () => { Empty.prototype = replacement; return 0; };
    if (Object.getPrototypeOf(new Empty(switchPrototype())) !== replacement || previous === replacement) return 17;
    const holder = {C: Point};
    const switchCallee = () => { holder.C = Replacement; return 80; };
    if (new holder.C(switchCallee()).x !== 80 || new holder.C(81).value !== 81) return 18;
    const method = { f() { return 1; } };
    try { new method.f(tick()); return 19; } catch (e) { if (e.name !== "TypeError" || ran !== 4) return 20; }
    return 0;
}
