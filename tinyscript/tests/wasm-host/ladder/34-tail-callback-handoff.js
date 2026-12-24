// Alternate tail transfers with non-tail getter and map reentry. Pending callbacks
// retain different cells even when their callees share a body and mutate its environment.
function invoice(initialRate) {
    let rate = initialRate, revision = 0, visits = 0;
    function settle(remaining, total, other) {
        ++visits;
        const held = { remaining, rate, revision };
        if (remaining === 0) return total + rate + revision;
        if (remaining % 4 === 0) {
            return [held].map(line => {
                const subtotal = other(remaining - 1, total + line.rate, settle);
                if (line !== held || line.revision !== revision || line.rate !== rate)
                    throw new Error('map callback lost invoice environment');
                return subtotal + line.remaining;
            })[0];
        }
        if (remaining % 4 === 2) {
            const receipt = { line: held, get amount() {
                const subtotal = other(remaining - 1, total + rate, settle);
                if (this.line !== held || this.line.revision !== revision)
                    throw new Error('getter lost invoice receiver or environment');
                return subtotal;
            } };
            const subtotal = receipt.amount;
            if (held.rate !== rate || held.revision !== revision)
                throw new Error('invoice state changed after getter return');
            return subtotal + held.remaining;
        }
        return settle(remaining - 1, total + rate, other);
    }
    return { settle, adjust(amount) { rate += amount; ++revision; },
        check(expected) {
            if (visits !== expected) throw new Error('invoice closure mutation count');
        } };
}

export function main() {
    const retail = invoice(2), wholesale = invoice(7);
    retail.adjust(1);
    wholesale.adjust(2);
    const first = retail.settle(720, 11, wholesale.settle);
    retail.adjust(2);
    const second = wholesale.settle(720, 11, retail.settle);
    wholesale.adjust(-3);
    const results = [first, second, retail.settle(720, 11, wholesale.settle),
        wholesale.settle(2, 11, retail.settle), retail.settle(0, 11, wholesale.settle)];
    // Each deep call visits its starting environment 361 times and the other 360.
    // The pending callbacks add 2 + 4 + ... + 720 = 360 * 361, independently of rate.
    if (JSON.stringify(results) !== '[134295,135021,133938,31,18]')
        throw new Error('mixed tail callback result');
    retail.check(1085);
    wholesale.check(1082);
    return results;
}
