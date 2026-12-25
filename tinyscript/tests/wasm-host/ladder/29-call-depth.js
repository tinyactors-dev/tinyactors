// Synchronous WASM calls use the engine stack. Compare finite, moderate recursion
// with bytecode here; engine-stack-check.mjs tests exhaustion in a constrained Node.
function chain(n) { return n === 0 ? 0 : 1 + chain(n - 1); }
class Order { constructor(n) { this.previous = n ? new Order(n - 1) : null; } }

export function tail(remaining, total) {
    return remaining === 0 ? total : tail(remaining - 1, total + 1);
}

export function overflow() {
    try { return chain(100000); }
    catch (_) { console.log('guest caught engine exhaustion'); return -1; }
    finally { console.log('guest finalized engine exhaustion'); }
}

export function main() {
    let order = new Order(32), orders = 0;
    while (order) { ++orders; order = order.previous; }
    const totals = [1, 2, 3].map(function settle(x) { return x < 48 ? settle(x + 1) : x; });
    let caught = false, finalized = 0;
    try { throw new RangeError('declined'); }
    catch (error) { caught = error instanceof RangeError && error.message === 'declined'; }
    finally { ++finalized; }
    return [chain(64), orders, totals.join(), caught, finalized, chain(16), tail(100000, 7)];
}
