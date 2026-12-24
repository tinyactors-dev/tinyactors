// Captured += operands are unknown tagged values in a saved activation, just as
// a renderer's write(chunk) callback is. Every primitive stays on the engine;
// objects must still run their conversion hooks in order, including recursion.
const events = [];

function receipt(initial) {
    let result = initial;
    return function write(chunk) {
        result += chunk;
        return result;
    };
}

function recursiveLine(depth) {
    if (!depth) return 'paid';
    return '' + { valueOf() { return recursiveLine(depth - 1); } };
}

function* suspendedReceipt() {
    const held = { id: 'order-31', invoice: ['retained'] };
    let result = 'invoice:';
    try {
        result += yield 'ready';
        yield result;
        result += yield held.id;
    } catch (error) {
        yield [error.name, result, held.invoice[0]];
    } finally {
        events.push('finally', held.id);
    }
    return held.id + ':' + result;
}

export function main() {
    const write = receipt('invoice:');
    for (const chunk of ['line', 2, true, null, undefined, 3n, -0, NaN])
        events.push(write(chunk));
    const number = receipt(1);
    events.push(number(2), number('items'), number(3n));
    const bigint = receipt(1n);
    events.push(String(bigint(2n)));
    try { bigint(1); } catch (error) { events.push(error.name); }
    events.push(String(bigint(3n)));
    try { write(Symbol('item')); } catch (error) { events.push(error.name); }
    events.push(write('after-symbol'));
    const symbol = receipt(Symbol('blocked'));
    try { symbol('invoice'); } catch (error) { events.push(error.name); }

    const hooks = receipt('');
    events.push(hooks({
        [Symbol.toPrimitive](hint) { events.push('primitive', hint); return 'custom'; }
    }));
    events.push(hooks({
        valueOf() { events.push('valueOf'); return {}; },
        toString() { events.push('toString'); return 'fallback'; }
    }));
    try {
        hooks({ valueOf() { events.push('throw'); throw 'declined'; } });
    } catch (error) { events.push(error); }
    try {
        hooks({ valueOf() { return {}; }, toString() { return {}; } });
    } catch (error) { events.push(error.name); }
    events.push(hooks('after-hook'));
    const left = {
        valueOf() { events.push('left'); return 'L'; }
    };
    const right = {
        valueOf() { events.push('right'); return 'R'; }
    };
    events.push(left + right, recursiveLine(40));

    const suspended = suspendedReceipt();
    events.push(suspended.next(), suspended.next('charged'), suspended.next(),
        suspended.next(Symbol('refund')), suspended.next());

    // A boxed numeric conversion must still preserve signed zero and NaN.
    for (const value of [-0, NaN, 0, 4])
        events.push(Object.is(+value, value), Object.is(Number(value), value));
    // Addition's wider guard must not turn other conversions into identities.
    for (const value of ['12', true, null, undefined, 1n, Symbol('amount')]) {
        try { events.push(+value); } catch (error) { events.push(error.name); }
        try { events.push(Number(value)); } catch (error) { events.push(error.name); }
    }
    return events;
}
