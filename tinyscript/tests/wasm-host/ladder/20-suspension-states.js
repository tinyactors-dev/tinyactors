// Every suspension returns from the engine. Locals, partially evaluated operands and pending
// completions must survive re-entry, including a return through a finally that itself yields.
const events = [];
let calls = 0;

function* checkout() {
    const order = { id: 'order-21', total: 21 };
    try {
        const adjustment = order.total + (yield order.id);
        yield adjustment;
    } catch (error) {
        yield `caught:${error}`;
    } finally {
        yield 'cleanup';
        events.push('closed');
    }
    return 'complete';
}

async function tax() {
    ++calls;
    await null;
    return 2;
}

async function charge() {
    let subtotal = 40;
    const pending = tax();
    Promise.resolve().then(() => { subtotal = 100; });
    const total = subtotal + await pending;
    events.push(`total:${total}:${calls}`);
    try {
        await Promise.reject('declined');
    } catch (error) {
        events.push(error);
    } finally {
        await null;
        events.push('settled');
    }
}

function* receipt() {
    const saved = { status: 'paid' };
    yield [1].map(() => {
        const nested = checkout();
        const order = nested.next();
        try {
            current.next();
        } catch (error) {
            return [order, error instanceof TypeError];
        }
        return false;
    });
    try { rejectReceipt(saved); } catch (error) { events.push(error.status); }
    yield saved.status;
    throw 'receipt-failed';
}

function rejectReceipt(order) {
    const failure = { status: order.status };
    throw failure;
}

let current;

export function main() {
    const first = checkout();
    events.push(first.next(), first.next(1), first.return('cancelled'), first.next(), first.next());
    const second = checkout();
    events.push(second.next(), second.throw('payment'), second.next(), second.next());
    const unstarted = checkout();
    events.push(unstarted.return('skipped'), unstarted.next());
    current = receipt();
    events.push(current.next(), current.next());
    try { current.next(); } catch (error) { events.push(error); }
    events.push(current.next());
    try { current.throw('completed'); } catch (error) { events.push(error); }
    events.push(current.return('returned'));
    charge();
    return events;
}
