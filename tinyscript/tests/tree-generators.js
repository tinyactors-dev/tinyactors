// Generators lowered from the tree: next, return and throw at a yield, through try, catch and
// finally, and a guest's call that makes the generator object.
function* counter(start) {
    let count = start;
    while (true) {
        const step = yield count;
        count += step === undefined ? 1 : step;
    }
}

function* receipt() {
    try {
        yield 1;
        yield 2;
    } finally {
        const late = yield 3;
        yield late;
    }
}

function* failing() {
    try {
        yield 1;
    } catch (error) {
        yield error + 1;
    }
    return 5;
}

export function main() {
    const orders = counter(10), refunds = counter(100);
    if (orders.next().value !== 10 || refunds.next().value !== 100) return 1;
    if (orders.next(5).value !== 15 || refunds.next().value !== 101) return 2;
    if (orders.next().value !== 16 || orders.next(-16).value !== 0) return 3;

    const closing = receipt();
    if (closing.next().value !== 1) return 4;
    const cleanup = closing.return(9);
    if (cleanup.value !== 3 || cleanup.done) return 5;
    const late = closing.next("late");
    if (late.value !== "late" || late.done) return 6;
    const ended = closing.next();
    if (ended.value !== 9 || !ended.done || !closing.next().done) return 7;

    const caught = failing();
    if (caught.next().value !== 1 || caught.throw(40).value !== 41) return 8;
    const last = caught.next();
    if (last.value !== 5 || !last.done) return 9;
    try { caught.throw(7); return 10; } catch (error) { if (error !== 7) return 11; }
    if (!caught.next().done) return 12;

    const fresh = counter(0);
    const early = fresh.return(3);
    if (early.value !== 3 || !early.done || !fresh.next().done) return 13;
    return 0;
}
