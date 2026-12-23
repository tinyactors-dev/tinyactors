// General intrinsic imports are module-local and frame imports also depend on their arity.
// Alternate modules and arities while getters and collection callbacks re-enter compiled code.
function temporaryRule(quote, source) {
    return new Function('quote', source)(quote);
}

export function main() {
    const events = [];
    const retained = { label: 'invoice', cents: 17 };
    const first = new Function('quote, order', `
        const describe = () => order.label;
        return [describe(), quote(order.cents), quote(order.cents, 2), quote(order.cents, 2, 3)];
    `);
    const second = new Function('quote, order', `
        const totals = [order.cents, 5].map(value => quote(value, 4));
        return [totals.join(':'), quote(order.cents, 6, 7), quote(order.cents)];
    `);
    const quote = (cents, fee = 0, tax = 0) => cents + fee + tax;
    const order = {
        get label() { events.push('label'); return retained.label; },
        get cents() {
            events.push('cents');
            if (events.length > 30) throw { code: 'payment-declined', label: retained.label };
            return retained.cents;
        },
    };
    const values = [];
    const temporary = [];
    for (let index = 0; index < 8; index++) {
        // These instances become unreachable between calls, so collection can unlink their slots.
        temporary.push(temporaryRule(quote, index % 2 ? 'return quote(10, 2, 3);' :
            'return [quote(10)].map(value => quote(value, 1))[0];'));
    }
    for (let index = 0; index < 4; index++) {
        values.push(first(quote, order));
        values.push(second(quote, order));
    }
    let caught;
    try { first(quote, order); }
    catch (error) { caught = error.code + ':' + error.label; }
    return { values, temporary, caught, retained, events };
}
