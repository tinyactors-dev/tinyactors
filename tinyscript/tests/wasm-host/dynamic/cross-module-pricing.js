// Resume each module's generators while the other module has live engine roots. Proxy calls,
// constructors and promise jobs also enter through compiled resume adapters, not generic calls.
const catalog = { fee: 7, label: 'invoice' };

function* receipts(adjust) {
    const receipt = { label: catalog.label, cents: 20 };
    yield adjust(receipt.cents) + catalog.fee;
    try { yield receipt.label; }
    finally { yield adjust(3); }
}

class Invoice {
    constructor(cents) { this.cents = cents + catalog.fee; }
    get total() { return this.cents; }
}

export async function main() {
    const adjust = new Function('cents', 'return cents * 2;');
    const quote = new Function('receipts, adjust, Invoice', `
        const retained = { label: 'pricing', cents: 11 };
        const iterator = receipts(adjust);
        const first = iterator.next();
        const second = iterator.next();
        const audit = iterator.return(42);
        const final = iterator.next();
        const wrapped = new Proxy(Invoice, {
            construct(target, args) { return Reflect.construct(target, args); }
        });
        const invoice = new wrapped(retained.cents);
        return [first, second, audit, final, invoice.total, retained.label];
    `);
    const values = quote(receipts, adjust, Invoice);
    const dynamicReceipts = new Function('return function* receipts(adjust) { const held = { cents: 13 }; yield adjust(held.cents); yield held.cents; };')();
    const iterator = dynamicReceipts(cents => adjust(cents) + catalog.fee);
    values.push(iterator.next(), iterator.next(), iterator.next());
    const asyncQuote = new Function('return async function quote(adjust) { const held = { cents: 17 }; const tax = await adjust(held.cents); return held.cents + tax; };')();
    values.push(await asyncQuote(async cents => {
        await Promise.resolve();
        return adjust(cents) + catalog.fee;
    }));
    return values;
}
