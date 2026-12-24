// A typed fallback needs a table identity, but does not publish the callee.
// An unrelated callback must not make that identity an arbitrary callback.
function quote(total: number): number { return Math.abs(total) + 2; }

function callbackOrders(count) {
    return count ? [count].map(() => callbackOrders(count - 1))[0] + 1 : 0;
}

function accessorOrders(count) {
    const order = { get total() { return count ? accessorOrders(count - 1) + 1 : 0; } };
    return order.total;
}

function convertedOrders(count) {
    return +{ valueOf() { return count ? convertedOrders(count - 1) + 1 : 0; } };
}

function boundOrders(count) {
    return count ? (() => boundOrders(count - 1)).bind(null)() + 1 : 0;
}

// Returning a function from a table body publishes it even when its other
// uses are direct calls. A captured local must remain a callback capability.
function returnedOrder(count, publish) {
    if (publish) return returnedOrder;
    return count ? [count].map(() => returnedOrder(count - 1, false))[0] + 1 : 0;
}

export function main() {
    const order = { total: -7 };
    const returned = returnedOrder(0, true);
    return [quote(order.total), callbackOrders(1200), accessorOrders(1200),
        convertedOrders(1200), boundOrders(1200), returned(1200, false)];
}
