// Spread elements in array literals, calls and new: each value of an iterable in
// order, through its iterator. Returns 0 when every check holds.
const counter = { [Symbol.iterator]() { let i = 0; return { next() { i++; return { done: i > 2, value: i }; } }; } };
function list(a, b, c) { return String(a) + String(b) + String(c) + arguments.length; }
const box = { k: 2, add(x, y) { return this.k * 10 + x + y; } };
function Pair(a, b) { this.sum = a + b; }
const count = (...xs) => xs.length;
function pairs() { let s = ""; for (const [a, b] of [[1], [2, 3]]) s += String(a) + String(b); return s; }
export function main() {
    if ([0, ...counter, ...[7, 8], ..."ab", 9].join() !== "0,1,2,7,8,a,b,9") return 1;
    if ([...[]].length !== 0) return 2;
    if (list(...[1, 2, 3]) !== "1233" || list(0, ...counter) !== "0123") return 3;
    if (box.add(...[3, 4]) !== 27 || box["add"](...[1], 1) !== 22) return 4;
    if (count(..."abcd", 5) !== 5) return 5;
    if (new Pair(...[1, 2]).sum !== 3 || !(new Pair(...[5], 6) instanceof Pair)) return 6;
    try { [...{}]; return 7; } catch (e) { if (!(e instanceof TypeError)) return 8; }
    if (pairs() !== "1undefined23") return 9;
    return 0;
}
