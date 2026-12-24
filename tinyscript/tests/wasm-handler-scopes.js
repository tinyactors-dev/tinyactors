// Saved handler scopes survive guest throws, thrown resume inputs and ordinary fallthrough.
function* orderWorkflow() {
    yield 'start';
    try {
        const quote = yield 'quote';
        try {
            yield quote.total;
            yield 'inner';
        } catch (error) {
            yield 'inner:' + error;
        }
        yield 'settle';
    } catch (error) {
        yield 'outer:' + error;
    }
    yield 'outside';
    throw 'unhandled';
}

function* uncaughtOrder() {
    const amount = yield 'amount';
    return +amount;
}

function expectValue(result, expected) {
    if (result.done || result.value !== expected) throw 'unexpected order state';
}

function expectThrow(action, expected) {
    try {
        action();
    } catch (error) {
        if (error === expected) return;
        throw error;
    }
    throw 'missing order failure';
}

export function main() {
    const getter = orderWorkflow();
    expectValue(getter.next(), 'start');
    expectValue(getter.next(), 'quote');
    expectValue(getter.next({ get total() { throw 'read'; } }), 'inner:read');
    // The inner catch's yield belongs to the outer handler, not to its own catch.
    expectValue(getter.throw('refund'), 'outer:refund');
    expectValue(getter.next(), 'outside');
    expectThrow(() => getter.throw('escape'), 'escape');

    const resumed = orderWorkflow();
    expectValue(resumed.next(), 'start');
    expectValue(resumed.next(), 'quote');
    expectValue(resumed.next({ total: 9 }), 9);
    expectValue(resumed.throw('payment'), 'inner:payment');
    expectValue(resumed.next(), 'settle');
    expectValue(resumed.next(), 'outside');
    // A guest throw after leaving both scopes must not reuse either old handler.
    expectThrow(() => resumed.next(), 'unhandled');

    const absent = uncaughtOrder();
    expectValue(absent.next(), 'amount');
    expectThrow(() => absent.throw('no-handler'), 'no-handler');
    const coercion = uncaughtOrder();
    expectValue(coercion.next(), 'amount');
    expectThrow(() => coercion.next({ valueOf() { throw 'coercion'; } }), 'coercion');
    return 0;
}
