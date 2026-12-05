// for-in and for-of heads: declaration patterns, and left-hand sides that
// assign a name, a member or a pattern each iteration. Returns 0 when every
// check holds.
export function main() {
    let s = "";
    for (const [a, b] in { xy: 1, zw: 2 }) s += a + b;
    if (s !== "xyzw") return 1;
    for (var { length } in { abc: 1 }) s = String(length);
    if (s !== "3") return 2;
    let p, q;
    for ([p, q] in { mn: 1 }) s = p + q;
    if (s !== "mn") return 3;
    const o = {};
    for ({ length: o.n } in { abcd: 1 }) s = String(o.n);
    if (s !== "4") return 4;
    for (o.key in { k: 1 }) s = o.key;
    if (s !== "k") return 5;
    let x = 0;
    for (x of [1, 2]) s = String(x);
    if (s !== "2" || x !== 2) return 6;
    let c, d;
    s = "";
    for ([c, d] of [[1, 2], [3]]) s += String(c) + String(d);
    if (s !== "123undefined") return 7;
    for ({ length: o.n } of ["ab"]) s = String(o.n);
    if (s !== "2") return 8;
    const fixed = 1;
    try { for (fixed of [1]) ; return 9; } catch (e) { if (!(e instanceof TypeError)) return 10; }
    // The head's names are in their dead zone while its expression runs.
    const outer = [1];
    try { for (const outer of [outer]) ; return 11; } catch (e) { if (!(e instanceof ReferenceError)) return 12; }
    try { for (let k in k) ; return 13; } catch (e) { if (!(e instanceof ReferenceError)) return 14; }
    return 0;
}
