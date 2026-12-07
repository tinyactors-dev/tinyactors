// node:timers for the suites harness: the global timers under Node.js's names; intervals and
// immediates are chains of timeouts.

const intervals = new Map(); // handle -> current timeout
let nextInterval = 1;

export const setTimeout = globalThis.setTimeout;
export const clearTimeout = globalThis.clearTimeout;

export function setInterval(callback, delay, ...args) {
    const handle = {interval: nextInterval++};
    const tick = () => {
        intervals.set(handle, globalThis.setTimeout(tick, delay));
        callback(...args);
    };
    intervals.set(handle, globalThis.setTimeout(tick, delay));
    return handle;
}

export function clearInterval(handle) {
    const timeout = intervals.get(handle);
    if (timeout === undefined) return;
    globalThis.clearTimeout(timeout);
    intervals.delete(handle);
}

export function setImmediate(callback, ...args) {
    return globalThis.setTimeout(() => callback(...args), 0);
}

export function clearImmediate(handle) {
    globalThis.clearTimeout(handle);
}

export const promises = {
    setTimeout: (delay, value) => new Promise((resolve) => globalThis.setTimeout(() => resolve(value), delay)),
    setImmediate: (value) => new Promise((resolve) => globalThis.setTimeout(() => resolve(value), 0)),
};

export default {setTimeout, clearTimeout, setInterval, clearInterval, setImmediate, clearImmediate, promises};
