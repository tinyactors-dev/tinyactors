// Waiting helpers for routines, jobs and handlers (§14): `sleep(ms, ctx)` and `untilAborted(ctx)`, which end with
// their context, leaving no timer or listener behind. Portable: timers and `AbortSignal` only.
/** The longest delay one timer takes (a longer one fires at once). */
const MAX_TIMER = 2 ** 31 - 1;
/**
 * Resolves after `ms` milliseconds; rejects with the abort reason once `context` is aborted, clearing its timer and
 * listener. Delays above the timer limit (2^31-1 ms) are chained timers.
 */
export function sleep(ms, context) {
    const signal = context.abortSignal;
    if (signal?.aborted)
        return Promise.reject(signal.reason);
    const { promise, resolve, reject } = Promise.withResolvers();
    let timer;
    const abort = () => {
        clearTimeout(timer);
        reject(signal?.reason);
    };
    const wait = (left) => {
        timer = setTimeout(() => {
            if (left > MAX_TIMER)
                return wait(left - MAX_TIMER);
            signal?.removeEventListener("abort", abort);
            resolve();
        }, Math.min(left, MAX_TIMER));
    };
    signal?.addEventListener("abort", abort, { once: true });
    wait(ms);
    return promise;
}
/** Resolves once `context` is aborted (never without an abort signal); leaves no listener behind. */
export function untilAborted(context) {
    const signal = context.abortSignal;
    if (signal === undefined)
        return new Promise(() => { });
    if (signal.aborted)
        return Promise.resolve();
    return new Promise((resolve) => signal.addEventListener("abort", () => resolve(), { once: true }));
}
//# sourceMappingURL=sleep.js.map