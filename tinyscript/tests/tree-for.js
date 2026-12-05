// for-of and for-in from the tree: break, continue, return and throw close the iterator; a for-in walks own then inherited keys.
function firstOver(a, n) { for (const x of a) { if (x > n) return x; } return -1; }
function stopAt(it) { for (const v of it) { if (v === 2) break; } return "done"; }
function returnAt(it) { for (const v of it) { if (v === 2) return "returned"; } return "end"; }
function throwAt(it) { for (const v of it) { if (v === 2) throw "thrown"; } return "end"; }
function skip(it) { for (const v of it) { if (v === 1) continue; if (v === 3) return v; } return 0; }
function outer(a, b) { L: for (const x of a) { for (const y of b) { if (y === x) continue L; if (y > 5) break L; } return x; } return "none"; }
function viaFinally(it) { for (const v of it) { try { if (v === 2) return "r"; } finally { if (v === 2) return "f"; } } return "e"; }
function has(o, k) { for (const key in o) { if (key === k) return true; } return false; }
function firstKey(o) { for (var key in o) { return key; } return "empty"; }
function nothing(o) { for (let key in o) { return "some"; } return "none"; }
function counter(limit, log) {
    return { [Symbol.iterator]() { let i = 0; return { next() { i = i + 1; return { value: i, done: i > limit }; }, return() { log.push("closed"); return {}; } }; } };
}
function pairs(rows) { let s = 0; for (const [k, v] of rows) s = s + k * v; return s; }
function assigned(rows) { let k = 0, v = 0; for ([k, v] of rows) {} return k * 10 + v; }
export function main() {
    if (firstOver([1, 5, 9], 4) !== 5 || firstOver([1], 4) !== -1 || firstOver("abc", "a") !== "b") return 1;
    let log = [];
    if (stopAt(counter(5, log)) !== "done" || log.length !== 1) return 2;
    log = [];
    if (stopAt(counter(1, log)) !== "done" || log.length !== 0) return 3;
    log = [];
    if (returnAt(counter(5, log)) !== "returned" || log.length !== 1) return 4;
    log = [];
    let caught = "";
    try { throwAt(counter(5, log)); } catch (e) { caught = e; }
    if (caught !== "thrown" || log.length !== 1) return 5;
    log = [];
    if (skip(counter(5, log)) !== 3 || log.length !== 1) return 6;
    if (outer([7], [1]) !== 7 || outer([1, 7], [1]) !== 7 || outer([1], [1]) !== "none" || outer([4], [9]) !== "none") return 7;
    log = [];
    if (viaFinally(counter(5, log)) !== "f" || log.length !== 1) return 8;
    if (!has({a: 1, b: 2}, "b") || has({a: 1}, "c") || has(null, "a")) return 9;
    const child = Object.create({inherited: 1});
    child.own = 2;
    if (firstKey(child) !== "own" || firstKey({}) !== "empty" || firstKey([7]) !== "0") return 10;
    if (nothing(undefined) !== "none" || nothing({x: 1}) !== "some") return 11;
    if (pairs([[1, 2], [3, 4]]) !== 14 || assigned([[1, 2], [3, 4]]) !== 34) return 12;
    return 0;
}
