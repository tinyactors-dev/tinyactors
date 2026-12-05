// The native job loop on a small fuel (tests/embedding.c, paced_jobs): check queues a chain of 200
// reactions, every seventh of which throws and is caught by the next; the drain at check's end runs
// them over many runs, with the session collected and parked between them. summary reads the outcome.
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
    return 0;
}

export function summary() {
    let sum = 0;
    for (const entry of log) sum += entry;
    return log.length * 100000 + sum;
}
