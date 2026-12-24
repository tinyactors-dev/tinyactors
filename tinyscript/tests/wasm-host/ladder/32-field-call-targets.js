// Known function-valued fields still need the real receiver, current value and lookup effects.
function expect(actual, expected, message) {
    if (actual !== expected) throw new Error(message);
    return actual;
}

function accrued(remaining) {
    return remaining ? 1 + accrued(remaining - 1) : 0;
}

function fieldQuotes() {
    const order = {
        fee: 7,
        quote(quantity) { return this.fee + quantity; }
    };
    const original = order.quote;
    const sibling = { fee: 100, quote: original };
    function invoice(quantity) { return order.quote(quantity) + 1; }
    const before = expect(invoice(2), 10, 'initial field receiver');
    const other = expect(sibling.quote(2), 102, 'same function, different receiver');
    const alias = order;
    function replace() {
        alias.quote = function (quantity) { return this.fee + accrued(quantity); };
    }
    replace();
    const after = expect(invoice(3500), 3508, 'alias replacement reaches recursive field target');
    order.fee = 11;
    const changedReceiver = expect(invoice(2), 14, 'replacement reads current receiver');
    const retained = expect(original.call({ fee: 30 }, 2), 32, 'retained field function identity');
    expect(sibling.quote(2), 102, 'alias mutation does not change sibling field');
    return [before, other, after, changedReceiver, retained];
}

function accessorQuotes() {
    let effects = '';
    const order = { fee: 13, quote(quantity) { return this.fee + quantity; } };
    function invoice(quantity) { return order.quote(quantity) + 1; }
    expect(invoice(2), 16, 'data field before accessor');
    const alias = order;
    const replacement = function (quantity) {
        effects += 'c';
        return this.fee + accrued(quantity);
    };
    Object.defineProperty(alias, 'quote', { configurable: true, get() {
        effects += 'g';
        expect(this === order, true, 'getter receiver');
        return replacement;
    } });
    const after = expect(invoice(3500), 3514, 'accessor replaces known data target');
    expect(effects, 'gc', 'getter and returned function run exactly once');

    function quantity() {
        effects += 'a';
        // The method is fetched before arguments run. Keep the fetched function and
        // receiver even when an argument replaces the descriptor and changes a field.
        Object.defineProperty(alias, 'quote', { configurable: true, writable: true,
            value() { effects += 'x'; return -100; } });
        alias.fee = 17;
        return 3;
    }
    const fetched = expect(order.quote(quantity()), 20, 'lookup precedes argument mutation');
    expect(effects, 'gcgac', 'accessor, argument and captured callee order');
    const current = expect(invoice(2), -99, 'next call sees descriptor replacement');
    expect(effects, 'gcgacx', 'replaced getter is not invoked again');

    const reason = { invoice: 'declined' };
    Object.defineProperty(alias, 'quote', { configurable: true, get() {
        effects += 't';
        throw reason;
    } });
    let caught = false;
    try { order.quote(quantity()); }
    catch (error) { caught = error === reason; }
    expect(caught, true, 'getter exception identity');
    expect(effects, 'gcgacxt', 'throwing getter skips argument and callee');
    return [after, fetched, current, caught, effects];
}

export function main() {
    return [fieldQuotes(), accessorQuotes()];
}
