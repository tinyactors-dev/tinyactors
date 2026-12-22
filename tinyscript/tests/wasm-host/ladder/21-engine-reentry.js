// Runtime operations that re-enter guest code must use compiled entries without bytecode sidecars.
const events = [];

class Invoice {
    constructor(total) { this.total = total; events.push(`invoice:${total}`); }
    get taxed() { events.push('get'); return this.total + 2; }
    set taxed(value) { events.push('set'); this.total = value - 2; }
}

function* receipts(invoice) {
    yield invoice.taxed;
    yield invoice.taxed;
}

export function main() {
    const invoice = Reflect.construct(Invoice, [40]);
    invoice.taxed = 44;
    const wrapped = new Proxy(invoice, {
        get(target, key) {
            events.push(`read:${String(key)}`);
            if (key === 'declined') throw { code: 'declined' };
            return Reflect.get(target, key);
        },
        set(target, key, value) { events.push(`write:${String(key)}`); return Reflect.set(target, key, value); },
    });
    const values = Array.from(receipts(invoice), value => value + wrapped.taxed);
    wrapped.taxed = 46;
    try { wrapped.declined; } catch (error) { events.push(error.code); }
    const Factory = new Proxy(Invoice, {
        construct(target, argumentsList) { events.push('construct'); return Reflect.construct(target, argumentsList); },
    });
    const created = new Factory(10);
    const price = new Proxy(function(value) { return value + 1; }, {
        apply(target, receiver, argumentsList) { events.push('apply'); return Reflect.apply(target, receiver, argumentsList) + 1; },
    });
    return { values, total: invoice.taxed, created: created.taxed, price: price(20), events };
}
