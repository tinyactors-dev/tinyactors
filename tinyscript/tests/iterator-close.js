// for-of over iterables other than the built-ins: the iteration protocol
// (Symbol.iterator, next, done, value), and IteratorClose when break leaves
// the loop before the iterator is done. Returns 0 when every check holds.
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
const literal = { [Symbol.iterator]() { let i = 0; return { next() { i++; return { done: i > 2, value: i }; } }; } };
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
    return 0;
}
