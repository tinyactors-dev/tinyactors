// Read hits must not retain the previous scheduler operation. Misses must save
// the current handlers/roots before getters, coercion or Proxy traps can run.
function field(order) { return order.total; }
function property(order, key) { return order[key]; }
function length(lines) { return lines.length; }
function method(lines) { return lines.map; }
function rawTotal(order) { return 1 + order.total; }
function parentOf(order) { return order.__proto__; }
function flags(expression) { return expression.flags; }

function tailOrder(remaining, order) {
    if (!remaining) return field(order);
    const total = field(order);
    if (total !== 17) throw new Error('lost tail read');
    return tailReceipt(remaining - 1, order, total);
}

function tailReceipt(remaining, order, total) {
    if (property(order, 'total') !== total) throw new Error('lost receipt read');
    if (!remaining) return rawTotal(order);
    return tailOrder(remaining - 1, order);
}

function* receipts(order) {
    const held = property(order, 'receipt');
    yield field(order);
    const extra = { total: 5, lines: [held] };
    yield property(extra.lines, 0) === held;
    try {
        field(order);
        property(null, 'total');
    } catch (reason) {
        yield [reason instanceof TypeError, held.id];
    }
    return property(order, 'receipt') === held;
}

export async function main() {
    const answers = [];
    const order = { total: 17, receipt: { id: 'invoice' } };
    answers.push(tailOrder(48, order), tailReceipt(49, order, 17));
    answers.push(property(order, ['to', 'tal'].join('')), property(order, 'missing'));
    const lines = [order, { total: 23 }];
    answers.push(length(lines), property(lines, -0).total, property(lines, '1').total);
    answers.push(method(lines) === Array.prototype.map, method(lines) === Array.prototype.map);
    const original = Array.prototype.map;
    Array.prototype.map = function () { return 'patched'; };
    try { answers.push(method(lines) === Array.prototype.map); }
    finally { Array.prototype.map = original; }
    answers.push(method(lines) === original);

    const parent = { 1: order, total: 31 };
    const sparse = [11, , 29];
    Object.setPrototypeOf(sparse, parent);
    answers.push(property(sparse, 1) === order, property(sparse, 9), property(sparse, 'length'));
    let accesses = 0;
    Object.defineProperty(parent, '1', { configurable: true, get() { accesses++; return order; } });
    answers.push(property(sparse, 1) === order, accesses);
    Object.defineProperty(order, 'tax', { get() { accesses++; throw order.receipt; } });
    try { property(order, 'tax'); }
    catch (reason) { answers.push(reason === order.receipt, accesses); }
    let conversions = 0;
    const key = { toString() { conversions++; return 'total'; } };
    answers.push(property(order, key), conversions);
    const badKey = { toString() { conversions++; throw order.receipt; } };
    try { property(order, badKey); }
    catch (reason) { answers.push(reason === order.receipt, conversions); }

    const proxy = new Proxy(parent, { get(target, key, receiver) {
        accesses++;
        return key === 'total' ? receiver.receipt : target[key];
    } });
    const inherited = { receipt: order.receipt };
    Object.setPrototypeOf(inherited, proxy);
    answers.push(field(inherited) === order.receipt, accesses);
    Object.setPrototypeOf(sparse, proxy);
    answers.push(property(sparse, 1) === order, accesses);
    const revocable = Proxy.revocable(lines, {});
    answers.push(length(revocable.proxy));
    revocable.revoke();
    try { length(revocable.proxy); }
    catch (reason) { answers.push(reason instanceof TypeError); }

    // Built-in raw getters are not data: __proto__ can materialize a prototype,
    // and RegExp flags can read user-defined flag getters and throw.
    answers.push(parentOf(order) === Object.prototype, parentOf(inherited) === proxy);
    const expression = /invoice/g;
    Object.defineProperty(expression, 'global', { get() { accesses++; throw order.receipt; } });
    try { flags(expression); }
    catch (reason) { answers.push(reason === order.receipt, accesses); }
    const typed = new BigInt64Array([41n]);
    answers.push(property(typed, 0) === 41n, property(typed, 2));

    const iterator = receipts(order);
    answers.push(iterator.next(), iterator.next(), iterator.next(), iterator.next());
    const held = property(order, 'receipt');
    await Promise.resolve(field(order));
    const after = { receipt: held, total: 43 };
    answers.push(field(after), property(after, 'receipt') === held);
    try {
        field(after);
        await Promise.reject(held);
    } catch (reason) { answers.push(reason === held, property(after, 'receipt') === held); }
    return answers;
}
