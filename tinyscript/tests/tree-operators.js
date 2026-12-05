// Unary, logical, nullish, conditional and comma operators and logical assignment, each in a
// function the tree lowering takes (tests/tree-assignment.js has the binary ones).
function negate(a) { return -a + -(-a); }
function plus(s) { return +s; }
function bits(a) { return ~a; }
function not(a) { return !a; }
function kinds(a, s) { return typeof a + typeof s + typeof true + typeof null; }
function nothing(a) { return void a; }
function and(a, b) { return a && b; }
function or(a, b) { return a || b; }
function chain(a, b, c) { return a && b && c || 7; }
function nullish(x, y) { return x ?? y; }
function choose(a) { return a > 1 ? "big" : "small"; }
function mixed(a) { return a ? 1 : "one"; }
function comma(a) { let b = 0; return (b = a, b + 1); }
function keywords() { return [true, false, null].length; }
function orAssign(x) { x ||= 5; return x; }
function andAssign(x) { x &&= 5; return x; }
function nullAssign(x) { x ??= 5; return x; }
function strings(s) { return s || "empty"; }
function sideEffects(a) { let n = 0; let r = a && (n = 1); return n + (r ? 10 : 20); }

export function main() {
    if (negate(3) !== 0) return 1;
    if (plus("42") !== 42) return 2;
    if (bits(5) !== -6) return 3;
    if (not(0) !== true || not(2) !== false) return 4;
    if (kinds(1, "s") !== "numberstringbooleanobject") return 5;
    if (nothing(3) !== undefined) return 6;
    if (and(1, 2) !== 2 || and(0, 2) !== 0) return 7;
    if (or(0, 2) !== 2 || or(3, 2) !== 3) return 8;
    if (chain(1, 2, 3) !== 3 || chain(1, 0, 3) !== 7) return 9;
    if (nullish(undefined, 4) !== 4 || nullish(null, 4) !== 4 || nullish(0, 4) !== 0) return 10;
    if (choose(2) !== "big" || choose(0) !== "small") return 11;
    if (mixed(1) !== 1 || mixed(0) !== "one") return 12;
    if (comma(4) !== 5) return 13;
    if (orAssign(0) !== 5 || orAssign(2) !== 2) return 14;
    if (andAssign(0) !== 0 || andAssign(2) !== 5) return 15;
    if (nullAssign(undefined) !== 5 || nullAssign(0) !== 0 || nullAssign(null) !== 5) return 16;
    if (strings("") !== "empty" || strings("a") !== "a") return 17;
    if (sideEffects(0) !== 20 || sideEffects(1) !== 11) return 18;
    return 0;
}
