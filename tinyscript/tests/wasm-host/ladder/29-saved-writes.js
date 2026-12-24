// Recursion requires saved bodies. The assignment in stamp is non-tail, while tailStamp returns
// its value directly. Run with --stress 1 too: writes must then defer to the driver's rooted poll.
function stamp(order, key, value, depth) {
    if (depth) return stamp(order, key, value, depth - 1);
    return [order[key] = value, order];
}

function tailStamp(order, key, value, depth) {
    if (depth) return tailStamp(order, key, value, depth - 1);
    return order[key] = value;
}

function expect(condition, message) {
    if (!condition) throw new Error(message);
}

export function main() {
    const order = { id: 'invoice', total: 1 };
    const payload = { receipt: 'kept' };
    for (const value of [-0, NaN, undefined, null, 'paid', payload]) {
        const result = stamp(order, 'total', value, 3);
        expect(Object.is(result[0], value) && result[1] === order && Object.is(order.total, value), 'assignment value');
        expect(Object.is(tailStamp(order, 'total', value, 3), value), 'tail assignment value');
    }
    // New layouts, overflow values, and runtime string keys exercise allocating plain writes.
    for (const key of ['status', 'region', 'currency', 'customer', 'receipt', 'shipment'])
        expect(stamp(order, key, payload, 2)[0] === payload && order[key] === payload, 'growing layout');
    for (let i = 0; i < 40; ++i) stamp(order, `receipt-${i}`, { id: i }, 2);
    for (let i = 0; i < 40; ++i) expect(order[`receipt-${i}`].id === i, 'growing record');
    stamp(order, 'total', payload, 2);

    let conversions = 0;
    const computed = { [Symbol.toPrimitive]() { ++conversions; return 'computed'; } };
    expect(stamp(order, computed, 7, 2)[0] === 7 && order.computed === 7 && conversions === 1, 'key conversion once');
    stamp(order, '7', 'numeric', 2);
    expect(order[7] === 'numeric', 'numeric key');
    const prototype = { region: 'eu' };
    stamp(order, '__proto__', prototype, 2);
    expect(Object.getPrototypeOf(order) === prototype, 'prototype setter');

    const errors = [];
    for (const target of [Object.freeze({ total: 1 }), Object.seal({ total: 1 }),
        Object.defineProperty({}, 'total', { value: 1, writable: false })]) {
        try { stamp(target, 'total', 2, 2); errors.push('written'); }
        catch (error) { errors.push(error.name); }
        try { stamp(target, 'extra', 3, 2); errors.push('added'); }
        catch (error) { errors.push(error.name); }
    }
    expect(errors.join() === 'TypeError,TypeError,written,TypeError,TypeError,added', 'own attributes');
    const fixedParent = Object.defineProperty({}, 'total', { value: 11, writable: false });
    const inherited = Object.create(fixedParent);
    try { stamp(inherited, 'total', 12, 2); errors.push('written'); }
    catch (error) { errors.push(error.name); }
    expect(inherited.total === 11 && !Object.hasOwn(inherited, 'total'), 'inherited read-only');
    Object.defineProperty(inherited, 'total', { writable: true, configurable: true, value: 0 });
    expect(stamp(inherited, 'total', 12, 2)[0] === 12 && inherited.total === 12, 'own data shadows read-only');

    let setters = 0;
    const marker = { reason: 'declined' };
    const tracked = Object.create({ set total(value) {
        ++setters;
        stamp(order, 'audit', value, 2); // Reenters saved code with another active frame.
        if (value === marker) throw marker;
    } });
    expect(stamp(tracked, 'total', payload, 2)[0] === payload && order.audit === payload, 'setter result');
    let setterRejected = false;
    try { tailStamp(tracked, 'total', marker, 2); }
    catch (error) { setterRejected = error === marker; }
    expect(setterRejected && setters === 2 && !Object.hasOwn(tracked, 'total'), 'setter exception exactly once');
    Object.defineProperty(order, 'total', { configurable: true, get() { return payload; } });
    try { stamp(order, 'total', 9, 2); errors.push('written'); }
    catch (error) { errors.push(error.name); }
    Object.defineProperty(order, 'total', { configurable: true, writable: true, value: 0 });
    expect(stamp(order, 'total', 13, 2)[0] === 13 && order.total === 13, 'descriptor replaced');

    let traps = 0;
    const proxy = new Proxy({}, { set(target, key, value, receiver) {
        ++traps;
        stamp(order, 'proxyAudit', value, 2);
        return true;
    } });
    expect(stamp(proxy, 'total', 17, 2)[0] === 17, 'proxy receiver');
    const proxyChild = Object.create(proxy);
    expect(stamp(proxyChild, 'total', 19, 2)[0] === 19 && !Object.hasOwn(proxyChild, 'total'), 'proxy parent');
    // An own data property shadows that proxy, so it is still a plain eligible write.
    Object.defineProperty(proxyChild, 'total', { writable: true, configurable: true, value: 0 });
    stamp(proxyChild, 'total', 23, 2);
    expect(traps === 2 && proxyChild.total === 23 && order.proxyAudit === 19, 'proxy shadowing');

    // An inherited native setter must run with the actual receiver, and reject its missing brand.
    const address = new URL('https://example.com/invoice');
    const addressChild = Object.create(address);
    let nativeRejected = false;
    try { stamp(addressChild, 'pathname', '/receipt', 2); }
    catch (error) { nativeRejected = error instanceof TypeError; }
    expect(nativeRejected && !Object.hasOwn(addressChild, 'pathname'), 'native setter receiver');

    // Keep a caller's live payload across allocating writes, a yield and a descriptor change.
    function* receipts() {
        const kept = { receipt: 'generator-root' };
        stamp(order, 'saved', kept, 2);
        yield kept;
        stamp(order, 'saved', kept, 2);
        return order.saved === kept && kept.receipt === 'generator-root';
    }
    const iterator = receipts();
    const first = iterator.next();
    expect(first.value === order.saved && !first.done, 'yield roots');
    Object.defineProperty(order, 'saved', { configurable: true, set(value) { stamp(order, 'savedAudit', value, 2); } });
    const last = iterator.next();
    expect(last.done && last.value === false && order.savedAudit === first.value, 'resumed frame');
    expect(errors.slice(-2).join() === 'TypeError,TypeError', 'deferred errors');
    return { fields: Object.keys(order).length, conversions, setters, traps, nativeRejected, errors };
}
