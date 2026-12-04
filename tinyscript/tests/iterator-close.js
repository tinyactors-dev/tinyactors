// for-of over iterables other than the built-ins: the iteration protocol
// (Symbol.iterator, next, done, value), and IteratorClose when break,
// return or throw leaves the loop before the iterator is done. Returns 0
// when every check holds.
function counter(log, limit) {
    return {
        [Symbol.iterator]() {
            let i = 0;
            return {
                next() { i++; return { done: i > limit, value: i }; },
                return() { log.push("return"); return {}; },
            };
        },
    };
}
function failing() {
    return { [Symbol.iterator]() { return { next() { return { done: false, value: 1 }; }, return() { throw new Error("close"); } }; } };
}
const literal = { [Symbol.iterator]() { let i = 0; return { next() { i++; return { done: i > 2, value: i }; } }; } };
function early(log) {
    for (const x of counter(log, 3)) if (x === 2) return x * 10;
    return 0;
}
export function main() {
    const log = [];
    let sum = 0;
    for (const x of counter(log, 3)) sum += x;
    if (sum !== 6 || log.length !== 0) return 1;
    for (const x of counter(log, 3)) if (x === 2) break;
    if (log.join() !== "return") return 2;
    sum = 0;
    for (const x of literal) sum += x;
    if (sum !== 3) return 3;
    log.length = 0;
    if (early(log) !== 20 || log.join() !== "return") return 4;
    log.length = 0;
    try { for (const x of counter(log, 3)) throw new Error("body"); } catch (e) { log.push(e.message); }
    if (log.join() !== "return,body") return 5;
    // A throw keeps its own error when return throws too; a break does not.
    try { for (const x of failing()) throw new Error("body"); } catch (e) { if (e.message !== "body") return 6; }
    try { for (const x of failing()) break; } catch (e) { if (e.message !== "close") return 7; }
    // An error in the head's pattern closes the iterator first.
    log.length = 0;
    try { for (const [a] of counter(log, 3)) ; } catch (e) { log.push(e.constructor.name); }
    if (log.join() !== "return,TypeError") return 8;
    // An inner built-in loop's break does not close the outer protocol loop.
    log.length = 0;
    for (const x of counter(log, 2)) for (const y of [1, 2]) if (y === 2) break;
    if (log.length !== 0) return 9;
    return 0;
}
