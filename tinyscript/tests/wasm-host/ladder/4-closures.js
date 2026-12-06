// Closures: counters that capture cells, a memoizer, and functions returned from functions.
function counter(start) {
    let value = start;
    return { next: () => ++value, reset: () => { value = start; } };
}

function memoize(f) {
    const cache = new Map();
    return (n) => {
        if (!cache.has(n)) cache.set(n, f(n));
        return cache.get(n);
    };
}

const fibonacci = memoize((n) => (n < 2 ? n : fibonacci(n - 1) + fibonacci(n - 2)));

export function main() {
    const a = counter(10), b = counter(100);
    a.next(); a.next(); b.next();
    const before = [a.next(), b.next()];
    a.reset();
    const adders = [1, 2, 3].map((k) => (x) => x + k);
    return { before, after: a.next(), fib: fibonacci(60), added: adders.map((add) => add(10)) };
}
