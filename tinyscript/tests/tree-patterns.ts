// Destructuring patterns lowered from the tree through the IR (src/lower-tree-pattern.c): object and
// array patterns, defaults, elisions, rests, nesting and computed keys in var, let and const
// declarations. The parameters are annotated: a parameter the token scanner infers as a number
// sends a caller with an object to the token compiler's dynamic copy instead.
function thrower() { throw 3; }
function boom(xs: any) { const [x = thrower()] = xs; return x; }
function sum2(o: any) { const {a, b} = o; return a + b; }
function first(xs: any) { const [x] = xs; return x; }
function pair(xs: any) { const [x, , y = 10] = xs; return x + y; }
function rest(xs: any) { const [h, ...t] = xs; return t; }
function nested(o: any) { const {p: [q, {r = 5}], ...others} = o; return q + r; }
function others(o: any) { const {p, ...more} = o; return more; }
function computed(o: any, k: any) { const {[k]: v = "none"} = o; return v; }
function vars(o: any) { var {a, b: [c, d = 4]} = o; return a + c + d; }
function escaped(o: any) { const {\u0061: x, b\u{63}} = o; return x + bc; }
function members(rows: any, t: any) {
    let total = 0;
    for ([t.first, t["sec" + "ond"], t.inner.deep, {x: t.inner["x"]}] of rows) total += t.first + t.second + t.inner.deep + t.inner.x;
    return total;
}
function arrayed(o: any) { let a, b; [a, b] = o; return a * 10 + b; }
function objected(o: any) { let a; ({x: a} = o); return a; }
function valued(o: any) { let a, b; const r = ({a, b} = o); return r; }
function reassigned(o: any) { let a, b, c; [a, {b, c: c = 9}] = o; return a + b + c; }
function memberwise(o: any, t: any) { [t.x, t.y.z] = o; return t; }
function strkey(o: any) { const {"x y": v, 0: w} = o; return v + w; }
export function main() {
    if (sum2({a: 1, b: 2}) !== 3) return 1;
    if (first([7, 8]) !== 7) return 2;
    if (pair([1, 2]) !== 11 || pair([1, 2, 3]) !== 4) return 3;
    const t = rest([1, 2, 3]);
    if (t.length !== 2 || t[0] !== 2) return 4;
    if (nested({p: [1, {}]}) !== 6 || nested({p: [1, {r: 2}]}) !== 3) return 5;
    const m = others({p: 1, q: 2, r: 3});
    if (m.p !== undefined || m.q !== 2 || m.r !== 3) return 6;
    if (computed({z: 4}, "z") !== 4 || computed({}, "z") !== "none") return 7;
    if (strkey({"x y": "a", 0: "b"}) !== "ab") return 8;
    let closed = 0;
    const it = { [Symbol.iterator]() { return { next() { return {value: 1, done: false}; }, return() { closed++; return {}; } }; } };
    if (first(it) !== 1 || closed !== 1) return 9;
    try { sum2(null); return 10; } catch (e) { if (!(e instanceof TypeError)) return 11; }
    let thrown = 0;
    const bad = { [Symbol.iterator]() { return { next() { return {value: undefined, done: false}; }, return() { thrown++; return {}; } }; } };
    try { boom(bad); } catch (e) { if (e !== 3 || thrown !== 1) return 12; }
    let opened = 0;
    const broken = { [Symbol.iterator]() { return { get next() { throw 4; }, return() { opened++; return {}; } }; } };
    try { first(broken); return 13; } catch (e) { if (e !== 4 || opened !== 0) return 14; }
    if (vars({a: 1, b: [2]}) !== 7) return 15;
    if (escaped({a: 1, bc: 2}) !== 3) return 16;
    if (members([[1, 2, 3, {x: 4}]], {inner: {}}) !== 10) return 17;
    if (arrayed([1, 2]) !== 12 || objected({x: 4}) !== 4) return 18;
    const assignedFrom = {a: 1, b: 2};
    if (valued(assignedFrom) !== assignedFrom) return 19;
    if (reassigned([1, {b: 2}]) !== 12) return 20;
    const written = memberwise([3, 4], {y: {}});
    if (written.x !== 3 || written.y.z !== 4) return 21;
    return 0;
}
