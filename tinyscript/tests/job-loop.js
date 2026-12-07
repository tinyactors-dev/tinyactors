// The native job loop on a small fuel (tests/embedding/runs.c, paced_jobs): check queues a chain of 200
// reactions, every seventh of which throws and is caught by the next, and starts 60 async functions
// (below); the drain at check's end runs them over many runs, with the session collected and parked between them. summary reads the outcome.
let log = [];

export function check() {
    log = [];
    let chain = Promise.resolve(0);
    for (let i = 0; i < 200; i++) {
        chain = chain.then((total) => {
            log.push(i);
            if (i % 7 === 3) throw new RangeError("declined " + i);
            return total + i;
        }).catch((error) => error.message.length);
    }
    chain.then((total) => log.push(total));
    settleAll();
    readStream();
    return 0;
}

export function summary() {
    let sum = 0;
    for (const entry of log) sum += entry;
    return log.length * 100000 + sum;
}

// The native async driver on the same small fuel: each order awaits a promise, a thenable and a
// chain, and every fifth one throws, so the driver pauses, parks and is collected mid-body.
async function settle(i) {
    const charged = await Promise.resolve(i);
    const noted = await { then(resolve) { resolve(charged * 2); } };
    if (i % 5 === 4) throw new RangeError("refused " + i);
    return noted + (await settleLater(i));
}
async function settleLater(i) {
    await null;
    return i;
}

function settleAll() {
    for (let i = 0; i < 60; i++) settle(i).then((total) => log.push(total), (error) => log.push(error.message.length));
    return 0;
}

// And the native async generator driver: a stream of orders read with for await, each step awaited,
// one of them rejected and caught by the reader.
async function* stream(count) {
    for (let i = 0; i < count; i++) {
        const order = await Promise.resolve(i);
        if (order === 7) yield Promise.reject(new RangeError("skipped " + order)).catch((e) => e.message.length);
        else yield order * 3;
    }
    return count;
}
async function readStream() {
    let total = 0;
    for await (const value of stream(30)) total += value;
    log.push(total);
}
