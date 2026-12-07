// setTimeout and clearTimeout over the host's timer.set and timer.cancel. main returns 0, or the
// number of the first check that failed. Each check's result is the same under Node.

function sleep(milliseconds) {
    return new Promise((resolve) => setTimeout(resolve, milliseconds));
}

export async function main() {
    // 1: timers run in the order of their deadlines, not of their calls.
    const order = [];
    setTimeout(() => order.push(20), 20);
    setTimeout(() => order.push(10), 10);
    setTimeout(() => order.push(0), 0);
    await sleep(40);
    if (order.join() !== "0,10,20") return 1;

    // 2: the extra arguments reach the handler, in order.
    const received = await new Promise((resolve) => setTimeout((a, b) => resolve([a, b]), 1, "x", 2));
    if (received[0] !== "x" || received[1] !== 2) return 2;

    // 3: a cleared timer does not run; one cleared from another timer's handler neither.
    let cleared = 0;
    const first = setTimeout(() => { cleared += 1; }, 5);
    clearTimeout(first);
    const later = setTimeout(() => { cleared += 10; }, 30);
    setTimeout(() => clearTimeout(later), 10);
    await sleep(50);
    if (cleared !== 0) return 3;

    // 4: clearing anything else, or a timer twice, does nothing.
    const twice = setTimeout(() => {}, 1);
    clearTimeout(twice);
    clearTimeout(twice);
    clearTimeout(undefined);
    clearTimeout("nothing");
    clearTimeout(12345);

    // 5: promise jobs run before a timer, even one of 0.
    const steps = [];
    setTimeout(() => steps.push("timer"), 0);
    Promise.resolve().then(() => steps.push("job"));
    await sleep(5);
    if (steps.join() !== "job,timer") return 5;

    // 6: a handler sets another timer.
    const chain = await new Promise((resolve) => setTimeout(() => setTimeout(() => resolve("inner"), 1), 1));
    if (chain !== "inner") return 6;

    // 7: the clock has moved by at least the timeout.
    const start = Date.now();
    await sleep(25);
    if (Date.now() - start < 24) return 7;

    // 8: a handler that is not callable is a TypeError.
    try {
        setTimeout(42, 1);
        return 8;
    } catch (error) {
        if (!(error instanceof TypeError)) return 8;
    }

    // 9: timers of one deadline run in the order they were set.
    const ties = [];
    setTimeout(() => ties.push("a"), 1);
    setTimeout(() => ties.push("b"), 1);
    setTimeout(() => ties.push("c"), 1);
    await sleep(5);
    if (ties.join() !== "a,b,c") return 9;

    // 10: a timer set after the others have run still runs.
    let after = false;
    setTimeout(() => { after = true; }, 3);
    await sleep(10);
    if (!after) return 10;
    return 0;
}
