// Genuine engine tail transfers: these finite calls exceed the native stack.
function orderTotal(remaining, total) {
    if (remaining === 0) return total;
    return orderTotal(remaining - 1, total + 1);
}

function shipment(remaining) {
    if (remaining === 0) return 'settled';
    return payment(remaining - 1);
}

function payment(remaining) {
    if (remaining === 0) return 'settled';
    return shipment(remaining - 1);
}

function dispatchOrder(next, remaining) {
    if (remaining === 0) return 'settled';
    return next(next, remaining - 1);
}

function branchOrder(remaining) {
    return remaining === 0 ? 'settled' : (null ?? branchOrder(remaining - 1));
}

function allocateReceipt(id) {
    return { id, lines: [id] };
}

function rootedOrder(remaining, receipt) {
    const held = allocateReceipt(remaining);
    const other = allocateReceipt(remaining + 1);
    if (other.id !== held.id + 1) throw new Error('lost receipt root');
    if (remaining === 0) return receipt.id;
    return rootedOrder(remaining - 1, held);
}

function rejectedTail(remaining, receipt) {
    if (remaining < 0) return receipt;
    if (remaining === 0) throw receipt;
    return rejectedTail(remaining - 1, receipt);
}

function dispatchReceipt(next, remaining, receipt) {
    return next(remaining, receipt);
}

function recoveredReceipt() {
    const held = allocateReceipt(41);
    try { return dispatchReceipt(rejectedTail, 100000, held); }
    catch (reason) {
        const other = allocateReceipt(42);
        return held.id + reason.id + other.id;
    }
}

function rejectOrder() {
    throw 'declined';
}

export function caughtOrder() {
    try { return rejectOrder(); }
    catch (reason) { return reason; }
}

let finalized = 0;
export function finalizedOrder() {
    try { return rejectOrder(); }
    finally { finalized++; }
}

// A catch/finally's own last return has no pending local handler or cleanup.
function catchTail(remaining) {
    try { throw 'retry'; }
    catch (reason) {
        if (remaining === 0) return reason;
        return catchTail(remaining - 1);
    }
}

function finallyTail(remaining) {
    try { return 'discarded'; }
    finally {
        if (remaining === 0) return 'settled';
        return finallyTail(remaining - 1);
    }
}

export function main() {
    if (orderTotal(100000, 0) !== 100000 || shipment(100000) !== 'settled' ||
        dispatchOrder(dispatchOrder, 100000) !== 'settled' || branchOrder(100000) !== 'settled' ||
        rootedOrder(10000, allocateReceipt(-1)) !== 1 || caughtOrder() !== 'declined' ||
        catchTail(100000) !== 'retry' || finallyTail(100000) !== 'settled' || recoveredReceipt() !== 124)
        throw new Error('tail transfer changed an order result');
    try { finalizedOrder(); }
    catch (reason) {
        if (reason !== 'declined' || finalized !== 1) throw new Error('lost finally');
        return 0;
    }
    throw new Error('lost order exception');
}
