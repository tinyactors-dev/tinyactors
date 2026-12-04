// Generator objects driven through next, return and throw (tests/cli.sh runs main; tests/embedding.c
// drives a ledger through next with a collection, a park that packs the heap and a host effect
// between its steps).

function* counter(start) {
    let count = start;
    while (true) {
        const step = yield count;
        count += step === undefined ? 1 : step;
    }
}

function* receipt(log) {
    try {
        yield 1;
        yield 2;
    } finally {
        log.push("closing");
        const late = yield 3;
        log.push(late);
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

    const log = [];
    const closing = receipt(log);
    if (closing.next().value !== 1) return 4;
    const cleanup = closing.return(9);
    if (cleanup.value !== 3 || cleanup.done || log.length !== 1 || log[0] !== "closing") return 5;
    const ended = closing.next("late");
    if (ended.value !== 9 || !ended.done || log[1] !== "late") return 6;
    const after = closing.next();
    if (after.value !== undefined || !after.done) return 7;

    const caught = failing();
    if (caught.next().value !== 1 || caught.throw(40).value !== 41) return 8;
    const last = caught.next();
    if (last.value !== 5 || !last.done) return 9;
    try { caught.throw(7); return 10; } catch (error) { if (error !== 7) return 11; }
    if (!caught.next().done) return 12;

    const fresh = counter(0);
    const early = fresh.return(3);
    if (early.value !== 3 || !early.done || !fresh.next().done) return 13;

    const prototype = Object.getPrototypeOf(orders);
    if (prototype !== counter.prototype || Object.getOwnPropertyNames(prototype).length !== 0) return 14;
    const generatorPrototype = Object.getPrototypeOf(prototype);
    if (typeof generatorPrototype.next !== "function" || generatorPrototype[Symbol.toStringTag] !== "Generator") return 15;
    if (orders[Symbol.iterator]() !== orders) return 16;
    return 0;
}

// The ledger: entries kept across its suspensions, a line logged at each step (a host effect inside
// a body run by next), and the sum of the entries' indexes when a step adds nothing.
function* entries(first) {
    const kept = [];
    for (let index = first; ; index++) {
        kept.push({ index, label: "entry " + index });
        const added = yield kept.length;
        console.log(added);
        if (added === 0) {
            let sum = 0;
            for (const entry of kept) sum += entry.index;
            return sum;
        }
    }
}

let ledger;

export function begin(first) {
    ledger = entries(first);
    return ledger.next().value;
}

export function advance(added) {
    return ledger.next(added).value;
}
