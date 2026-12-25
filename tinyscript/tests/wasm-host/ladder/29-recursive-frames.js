// Moderate non-tail activations preserve their values and handlers on the engine stack.
function invoice(n) {
    try {
        if (n === 48) throw new RangeError('declined');
        return 2 + invoice(n + 1);
    }
    catch (error) {
        if (n !== 20) throw error;
        return error instanceof RangeError ? 2 : -1;
    }
}

function even(n) { return n === 0 ? 0 : 1 + odd(n - 1); }
function odd(n) { return n === 0 ? 0 : 1 + even(n - 1); }

// Only every hundredth call is non-tail, even though both calls target the same body.
function bill(n, total) {
    if (!n) return total;
    if (n % 100 === 0) return 1 + bill(n - 1, total);
    return bill(n - 1, total + 1);
}

function callbacks(n) {
    return n ? [n].map(() => callbacks(n - 1))[0] + 1 : 0;
}

function items(n) {
    const order = { total: n, text: `order-${n}` };
    const rest = n ? items(n - 1) : 0;
    if (order.text !== `order-${order.total}`) throw new Error('lost recursive root');
    return rest + order.total;
}

export function main() {
    const recovered = [invoice(0), invoice(5)];
    let finalized = 0;
    function settle(n) {
        try {
            if (n === 0) throw new Error('declined');
            return 1 + settle(n - 1);
        } catch (error) {
            if (n !== 3) throw error;
            return error.message === 'declined' ? 7 : -1;
        } finally { ++finalized; }
    }
    return [recovered.join(), even(128), items(64), settle(6), finalized, even(32), callbacks(32), bill(10000, 9)];
}
