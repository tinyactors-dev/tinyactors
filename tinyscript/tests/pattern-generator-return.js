// A generator's return() while it waits at a yield inside an array pattern closes the pattern's
// iterator (IteratorClose of a return completion), the innermost pattern's first, before an
// enclosing finally; a close that throws, or returns no object, throws. Returns 0 when every check holds.
function orders(log, result) {
    return { [Symbol.iterator]() { return { next() { log.push("next"); return { done: false, value: undefined }; },
        return() { log.push("return"); return result; } }; } };
}
function closes() {
    const log = [];
    function* lines() { let first; [first = yield] = orders(log, {}); log.push("after"); }
    const it = lines();
    it.next();
    const result = it.return(5);
    return log.join() === "next,return" && result.value === 5 && result.done;
}
function noObject() {
    const log = [];
    function* lines() { let first; [first = yield] = orders(log, null); }
    const it = lines();
    it.next();
    try { it.return(5); return false; } catch (error) { return error instanceof TypeError && log.join() === "next,return"; }
}
function nested() {
    const log = [];
    const inner = { [Symbol.iterator]() { return { next() { return { done: false, value: undefined }; }, return() { log.push("inner"); return {}; } }; } };
    const outer = { [Symbol.iterator]() { return { next() { return { done: false, value: inner }; }, return() { log.push("outer"); return {}; } }; } };
    function* lines() { try { let first; [[first = yield]] = outer; } finally { log.push("finally"); } }
    const it = lines();
    it.next();
    it.return(1);
    return log.join() === "inner,outer,finally";
}
function resumed() {
    const log = [];
    function* lines() { const [first = yield 1] = orders(log, {}); return first; }
    const it = lines();
    it.next();
    return it.next(9).value === 9 && log.join() === "next,return";
}
export function main() {
    if (!closes()) return 1;
    if (!noObject()) return 2;
    if (!nested()) return 3;
    if (!resumed()) return 4;
    return 0;
}
