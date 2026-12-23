// Run with --stress 1: pending receivers/arguments, loop carries and catch-only locals must
// survive allocating calls, without changing evaluation order or the actual argument count.
const events = [];

function pack(label, total) {
    events.push(label);
    return { lines: [{ total }], label };
}

function price(order) {
    return pack('price', order.lines[0].total + 2);
}

function desk(label) {
    events.push('receiver:' + label);
    return {
        label,
        issue(order, quote) {
            events.push('issue:' + this.label);
            return [this.label, order.label, order.lines[0].total,
                arguments.length, 1 in arguments, quote === undefined,
                quote === undefined ? 0 : quote.lines[0].total];
        }
    };
}

function receiptKey() {
    events.push('key');
    return 'issue';
}

// Make the program's call width larger than either receipt method invocation below.
function shipmentTotal(a, b, c, d, e, f, g, h) {
    return a + b + c + d + e + f + g + h;
}

function reject(order) {
    const quote = price(pack('declined-quote', order.lines[0].total));
    throw { reason: 'declined', total: quote.lines[0].total };
}

function* suspendedReceipt() {
    // Neither the receiver nor the first argument has another reference while the later
    // argument allocates, yields, and allocates again on resumption.
    return desk('suspended')[receiptKey()](pack('pending', 30),
        price(pack('resumed', yield price(pack('approval', 3)))));
}

export function main() {
    const receipts = [];
    receipts.push(shipmentTotal(1, 2, 3, 4, 5, 6, 7, 8));
    receipts.push(desk('nested')[receiptKey()](pack('fresh', 10),
        price(price(pack('nested-quote', 10)))));
    receipts.push(desk('omitted').issue(pack('omitted-order', 20)));
    receipts.push(desk('explicit').issue(pack('explicit-order', 21), undefined));

    let carried = pack('carry', 40);
    for (let index = 0; index < 3; ++index) {
        const next = price(pack('loop-quote', index));
        if (index < 2) continue;
        receipts.push(desk('loop').issue(carried, next));
    }

    const rejected = pack('catch-only', 50);
    try {
        reject(pack('payment', 7));
    } catch (error) {
        receipts.push(desk(error.reason).issue(rejected, pack('recovery', error.total)));
    }

    const approval = suspendedReceipt();
    const pending = approval.next();
    receipts.push(['yield', pending.value.lines[0].total, pending.done]);
    // Collect between suspension and resumption as well as inside the pending call.
    receipts.push(price(pack('waiting', 60)).lines[0].total);
    const completed = approval.next(8);
    receipts.push(completed.value, completed.done, approval.next().done);
    return { receipts, events };
}
