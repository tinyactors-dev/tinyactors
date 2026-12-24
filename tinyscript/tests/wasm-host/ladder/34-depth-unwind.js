// A deep throw must cross saved and ordinary frames back to a shallow catch. Reuse the
// same closure after rejection and success; each activation has live mutable state.
function invoice(rate) {
    let revision = 0, completed = 0;
    const retained = [];
    function run(depth, reject) {
        ++revision;
        const stamp = revision;
        const declined = { rate, stamp };
        let next = 0;
        function line(remaining) {
            const receipt = { amount: remaining + rate, stamp, settled: false };
            if (remaining === 0 || remaining === depth)
                retained.push(() => [receipt.amount, receipt.stamp, receipt.settled]);
            try {
                if (remaining === 0) {
                    if (reject) throw declined;
                    return receipt.amount;
                }
                const subtotal = line(remaining - 1);
                if (receipt.stamp !== stamp || receipt.settled)
                    throw new Error('invoice local changed during return');
                return subtotal + receipt.amount;
            } finally {
                if (remaining !== next || receipt.amount !== remaining + rate ||
                    receipt.stamp !== stamp || receipt.settled)
                    throw new Error('invoice unwind order or local state');
                receipt.settled = true;
                ++next;
                ++completed;
            }
        }
        let result = -1, caught = false;
        try { result = line(depth); }
        catch (error) {
            if (!reject || error !== declined || next !== depth + 1)
                throw new Error('invoice did not unwind to shallow catch');
            caught = true;
            declined.stamp += 10;
        }
        const expected = depth * (depth + 1) / 2 + (depth + 1) * rate;
        if (caught !== reject || result !== (reject ? -1 : expected) || next !== depth + 1)
            throw new Error('invoice result or cleanup count');
        return result;
    }
    return { run, check() {
        if (completed !== 1446 || revision !== 4 ||
            JSON.stringify(retained.map(read => read())) !== JSON.stringify([
                [720 + rate, 1, true], [rate, 1, true],
                [720 + rate, 2, true], [rate, 2, true],
                [2 + rate, 3, true], [rate, 3, true],
                [rate, 4, true]
            ])) throw new Error('retained invoice cells changed after reuse');
    } };
}

export function main() {
    const order = invoice(3);
    const results = [order.run(720, true), order.run(720, false),
        order.run(2, true), order.run(0, false)];
    order.check();
    return results;
}
