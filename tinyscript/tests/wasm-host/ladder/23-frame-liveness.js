// Engine-only temporaries mix with locals needed across ordinary calls, exceptional edges and
// suspensions. Run with --stress 1 too: ordinary calls must keep the selected references rooted.
const events = [];

function collectInvoice(value) {
    return { amount: value, items: [{ status: 'charged' }] };
}

function decline() {
    throw { status: 'declined' };
}

function* invoices(order, count) {
    const held = { id: order.id, total: order.total };
    let carry = 0;
    try {
        for (let index = 0; index < count; ++index) {
            // These arithmetic temporaries die before the call; carry and held do not.
            const doubled = index * 2;
            const adjusted = doubled + 3;
            carry = adjusted - index;
            const invoice = collectInvoice(carry);
            events.push(held.id, invoice.items[0].status);
            if (index === 1) continue;
            const total = held.total + (yield invoice.amount);
            events.push(total);
            switch (index) {
                case 0: carry += 10; break;
                case 2: carry += 20; break;
                default: carry += 30;
            }
            if (index === 2) break;
        }
        // This object is read only on the exceptional edge of an ordinary call.
        const rejected = { id: held.id, total: held.total + carry };
        try {
            decline();
        } catch (error) {
            yield [rejected.id, rejected.total, error.status];
        }
    } finally {
        yield `cleanup:${held.id}:${carry}`;
    }
    return held.total + carry;
}

async function settle(order) {
    const retained = { id: order.id, total: order.total };
    for (let index = 0; index < 2; ++index) {
        const doubled = index * 2;
        const due = doubled + retained.total;
        const charged = collectInvoice(due);
        await Promise.resolve(charged.amount);
        events.push(retained.id, charged.items[0].status);
    }
    try {
        await Promise.reject('retry');
    } catch (error) {
        events.push(error, retained.total);
    }
}

export function main() {
    const first = invoices({ id: 'order-23', total: 40 }, 4);
    events.push(first.next(), first.next(2), first.next(4), first.next(), first.next());
    const interrupted = invoices({ id: 'order-24', total: 50 }, 3);
    events.push(interrupted.next(), interrupted.return('cancelled'), interrupted.next());
    const rejected = invoices({ id: 'order-25', total: 60 }, 1);
    events.push(rejected.next(), rejected.throw('refund'));
    try { rejected.next(); } catch (error) { events.push(error); }
    settle({ id: 'order-26', total: 70 });
    return events;
}
