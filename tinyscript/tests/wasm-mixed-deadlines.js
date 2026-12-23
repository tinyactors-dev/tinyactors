// Both selectors must use deadlines, not queue priority or insertion order. Run the same
// assertions during top-level await (an in-call service poll) and from an exported async main.
async function ordered(atomicFirst, overdue) {
    const words = new Int32Array(new SharedArrayBuffer(8));
    const events = [];
    let atomic, timer;
    // Register the later event first so FIFO across unrelated deadlines cannot pass this test.
    if (atomicFirst) {
        timer = new Promise(resolve => setTimeout(() => { events.push('timer'); resolve(); }, 30));
        atomic = Atomics.waitAsync(words, 0, 0, 3).value;
    } else {
        atomic = Atomics.waitAsync(words, 0, 0, 30).value;
        timer = new Promise(resolve => setTimeout(() => { events.push('timer'); resolve(); }, 3));
    }
    const settled = atomic.then(value => events.push(value));
    // Make both deadlines expire before the first host poll, testing selection of overdue work.
    if (overdue) Atomics.wait(words, 1, 0, 50);
    await Promise.all([settled, timer]);
    return events.join() === (atomicFirst ? 'timed-out,timer' : 'timer,timed-out');
}

async function check() {
    if (!await ordered(true, false)) return 1;
    if (!await ordered(false, false)) return 2;
    if (!await ordered(true, true)) return 3;
    if (!await ordered(false, true)) return 4;

    // A timer wakes an unbounded waiter; its jobs must run before any later timer is selected.
    const words = new Int32Array(new SharedArrayBuffer(4));
    let cancelled = false, notified = -1;
    const later = setTimeout(() => { cancelled = true; }, 30);
    const pending = Atomics.waitAsync(words, 0, 0).value;
    setTimeout(() => { notified = Atomics.notify(words, 0); }, 3);
    if (await pending !== 'ok' || notified !== 1) return 5;
    clearTimeout(later);
    await new Promise(resolve => setTimeout(resolve, 35));
    if (cancelled) return 6;

    // An atomic timeout can cancel a timer too, without waiting for that timer's deadline.
    const cancelledByAtomic = setTimeout(() => { cancelled = true; }, 30);
    await Atomics.waitAsync(words, 0, 0, 3).value;
    clearTimeout(cancelledByAtomic);
    await new Promise(resolve => setTimeout(resolve, 35));
    return cancelled ? 7 : 0;
}

const opened = await check();
if (opened !== 0) throw new Error(`mixed top-level deadlines: ${opened}`);

export async function main() {
    return await check();
}
