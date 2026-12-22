// Reentrant TypeScript built-ins must run on the engine, including their private helpers and
// async continuations, while preserving values across guest callbacks and collections.
export async function main() {
    const events = [];
    const items = new Proxy({
        length: 3,
        get 0() { events.push('first'); return { total: 10 }; },
        get 1() { events.push('second'); return { total: 20 }; },
        get 2() { events.push('third'); return { total: 30 }; },
    }, {
        get(target, key) { return Reflect.get(target, key); },
    });
    const mapped = Array.prototype.map.call(items, (invoice, index) => {
        const nested = JSON.parse('{"fee":2}', (key, value) => key === 'fee' ? value + index : value);
        return invoice.total + nested.fee;
    });
    let caught;
    try {
        Array.from(items, () => { throw { code: 'payment-declined' }; });
    } catch (error) { caught = error.code; }
    const asynchronous = await Array.fromAsync(items, async (invoice, index) => {
        await Promise.resolve(index);
        return invoice.total + index;
    });
    const assigned = Object.assign({}, { get total() { return mapped[0] + asynchronous[2]; } });
    return { mapped, asynchronous, caught, assigned, events };
}
