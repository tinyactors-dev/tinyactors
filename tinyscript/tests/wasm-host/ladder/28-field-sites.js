// The same named-read site sees new receivers, two layouts, shape changes and prototype writes.
// Unknown parameters keep these reads named rather than compiler-guarded shape_read operations.
function total(order) { return order.total; }
function parent(order) { return order.__proto__; }
function length(order) { return order.length; }
function flags(expression) { return expression.flags; }

function* receipts(orders) {
    for (const order of orders) yield total(order) + (yield order.total);
}

export function main() {
    const answers = [];
    const orders = [];
    for (let i = 0; i < 80; ++i)
        orders.push(i % 2 ? { id: i, total: i, tax: 1 } : { total: i, tax: 2, id: i });
    let sum = 0;
    for (let round = 0; round < 3; ++round)
        for (const order of orders) sum += total(order);
    answers.push(sum);
    const order = { total: 11, tax: 2, id: 'invoice' };
    answers.push(total(order));
    order.total = 17;
    answers.push(total(order));
    delete order.total;
    answers.push(total(order));
    order.total = 23;
    answers.push(total(order));
    Object.defineProperty(order, 'total', { configurable: true, get() { return ++sum; } });
    answers.push(total(order), total(order));
    Object.defineProperty(order, 'total', { configurable: true, writable: true, value: 29 });
    answers.push(total(order));

    // Own-slot hits reread the value, including numbers and names that are live when inherited.
    for (const value of [-0, NaN, Infinity, undefined, null, 'paid']) {
        order.total = value;
        answers.push(Object.is(total(order), value), Object.is(total(order), value));
    }
    const invoice = { length: 3, tax: 1, fee: 2 };
    answers.push(length(invoice), length(invoice));
    invoice.length = 9;
    answers.push(length(invoice));

    const rates = { total: 31, length: 3 };
    const inherited = { id: 'subscription', tax: 1, fee: 2 };
    Object.setPrototypeOf(inherited, rates);
    answers.push(total(inherited), total(inherited));
    rates.total = 37;
    answers.push(total(inherited));
    Object.defineProperty(rates, 'total', { configurable: true, get() { return ++sum; } });
    answers.push(total(inherited), total(inherited));
    const replacement = { total: 41, length: 5 };
    Object.setPrototypeOf(inherited, replacement);
    answers.push(total(inherited), parent(inherited) === replacement);
    const sibling = { id: 'renewal', tax: 2, fee: 3 };
    Object.setPrototypeOf(sibling, rates);
    answers.push(parent(sibling) === rates, parent(inherited) === replacement);
    answers.push(length(inherited));
    replacement.length = 7;
    answers.push(length(inherited));
    Object.setPrototypeOf(inherited, new Proxy(replacement, { get(target, key) {
        return key === 'total' ? ++sum : target[key];
    } }));
    answers.push(total(inherited), total(inherited));

    const iterator = receipts(orders.slice(0, 2));
    answers.push(iterator.next(), iterator.next(5), iterator.next(), iterator.next(7), iterator.next());
    const expressions = [/invoice/g, /receipt/i];
    for (const expression of expressions) { expression.invoice = 1; expression.receipt = 2; }
    answers.push(expressions.map(flags), expressions.map(flags));
    // Builtins read descriptor fields and execute callbacks while primary site entries are warm.
    const descriptor = { value: 43, enumerable: true, writable: true, configurable: true };
    Object.defineProperty(order, 'total', descriptor);
    answers.push(total(order), JSON.stringify(orders.slice(0, 2)));
    return answers;
}
