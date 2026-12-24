// Repeated dynamic reads must observe data, accessor and prototype changes.
function statusOf(order) { return order.status; }
function firstOf(order) { return order['0']; }
function same(left, right) { return left === right; }

export function main() {
    const values = [];
    const parent = {status: 'queued'};
    const order = Object.create(parent);
    for (let i = 0; i < 3; ++i) values.push(statusOf(order));
    parent.status = 'accepted';
    values.push(statusOf(order));
    order.status = 'paid';
    values.push(statusOf(order));
    order.status = 'shipped';
    values.push(statusOf(order));
    delete order.status;
    values.push(statusOf(order));
    let calls = 0;
    Object.defineProperty(parent, 'status', {configurable: true, get() { ++calls; return this.code; }});
    order.code = 'delivered';
    values.push(statusOf(order), statusOf(order), calls);
    Object.defineProperty(order, 'status', {configurable: true, value: 'returned'});
    values.push(statusOf(order));
    delete order.status;
    Object.setPrototypeOf(order, {status: 'cancelled'});
    values.push(statusOf(order));
    Object.setPrototypeOf(order, new Proxy({}, {get(target, key, receiver) { return key === 'status' ? receiver.code : undefined; }}));
    values.push(statusOf(order));

    const single = {status: 'draft'};
    values.push(statusOf(single), statusOf(single));
    single.status = 'paid';
    values.push(statusOf(single));
    Object.defineProperty(single, 'status', {get() { ++calls; return 'complete'; }});
    values.push(statusOf(single), statusOf(single), calls);

    const shaped = {id: 1, status: 'draft', total: 12, currency: 'EUR'};
    values.push(statusOf(shaped));
    shaped.status = 'submitted';
    values.push(statusOf(shaped));
    Object.defineProperty(shaped, 'status', {configurable: true, get() { return 'fulfilled'; }});
    values.push(statusOf(shaped));
    delete shaped.status;
    Object.setPrototypeOf(shaped, {status: 'archived'});
    values.push(statusOf(shaped));
    const indexed = new Uint8Array([4, 9]);
    values.push(indexed['0']);
    indexed[0] = 7;
    values.push(indexed['0']);
    const boxed = new String('AB');
    boxed.id = 1;
    boxed.status = 'queued';
    boxed.total = 12;
    boxed.currency = 'EUR';
    values.push(firstOf(boxed));

    const text = ['ful', 'filled'].join('');
    const symbol = Symbol('order');
    const equalities = [
        same('fulfilled', text), same(text, text), same(text, 'fulfill'),
        same('', ''), same('a\u0000b', ['a', '\u0000', 'b'].join('')),
        same('\ud800', '\ud800'), same('\ud800', '\ud801'),
        same('€🚀', ['€', '🚀'].join('')), same('ab', 'ac'),
        same(0, -0), same(NaN, NaN), same(1, 1), same(1, '1'),
        same(null, undefined), same(undefined, undefined), same(null, null),
        same(true, true), same(true, false), same(order, order), same(order, {}),
        same(symbol, symbol), same(symbol, Symbol('order')),
        same(12345678901234567890n, BigInt('12345678901234567890')),
        same(12345678901234567890n, 12345678901234567891n)
    ];
    return JSON.stringify([values, equalities]);
}
