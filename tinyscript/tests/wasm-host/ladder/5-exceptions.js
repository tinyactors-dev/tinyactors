// Exceptions: thrown by the program and by the runtime (a TypeError, a RangeError), caught, rethrown
// across calls, and finally blocks.
class PaymentError extends Error {
    constructor(order, reason) {
        super(`order ${order}: ${reason}`);
        this.name = "PaymentError";
        this.order = order;
    }
}

function charge(order, amount) {
    if (amount <= 0) throw new PaymentError(order, "nothing to charge");
    if (amount > 1000) throw new RangeError(`limit exceeded by ${amount - 1000}`);
    return amount;
}

export function main() {
    const log = [];
    for (const [order, amount] of [[1, 50], [2, 0], [3, 5000]]) {
        try {
            log.push(`charged ${charge(order, amount)}`);
        } catch (error) {
            log.push(`${error.name}: ${error.message}`);
        } finally {
            log.push(`done ${order}`);
        }
    }
    try {
        const missing = null;
        missing.total;
    } catch (error) {
        log.push(error instanceof TypeError ? "TypeError" : "other");
    }
    try {
        try { throw new PaymentError(9, "declined"); } catch (error) { throw error; }
    } catch (error) {
        log.push(error.order);
    }
    return log;
}
