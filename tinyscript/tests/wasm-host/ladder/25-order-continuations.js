// Nested retry loops retain pending operands across yields. Abrupt resumptions must leave the
// switch, enter the right catch, and finish suspended audit/release work before completing.
const events = [];

function* reconcile(orders) {
    try {
        ordersLoop: for (let index = 0; index < orders.length; ++index) {
            const order = orders[index];
            for (let attempt = 0; attempt < 2; ++attempt) {
                try {
                    let total;
                    switch (attempt) {
                        case 0:
                            total = order.total + (yield `quote:${order.id}`);
                            break;
                        default:
                            total = 2 * (yield `retry:${order.id}`);
                    }
                    events.push(`total:${order.id}:${attempt}:${total}`);
                    if (total < 0) continue ordersLoop;
                    if (total > 100) break ordersLoop;
                } catch (error) {
                    const recovered = order.total + (yield `recover:${order.id}:${error}`);
                    events.push(`recovered:${order.id}:${recovered}`);
                } finally {
                    yield `audit:${order.id}:${attempt}`;
                    events.push(`audited:${order.id}:${attempt}`);
                }
            }
        }
    } finally {
        yield 'release';
        events.push('released');
    }
    return 'settled';
}

function drive(name, actions) {
    events.push(name);
    const process = reconcile([{ id: 'order-25-a', total: 10 }, { id: 'order-25-b', total: 20 }]);
    for (const action of actions) {
        try {
            let result;
            switch (action[0]) {
                case 'throw': result = process.throw(action[1]); break;
                case 'return': result = process.return(action[1]); break;
                default: result = process.next(action[1]);
            }
            events.push([result.value, result.done]);
        } catch (error) {
            events.push(`failed:${error}`);
        }
    }
}

export function main() {
    // Continue the outer loop, then leave it from the other switch arm after resumption.
    drive('branches', [['next'], ['next', -20], ['next'], ['next', 2], ['next'],
        ['next', 60], ['next'], ['next'], ['next']]);
    // The injected throw reaches the catch with its own pending operand, then retries normally.
    drive('caught', [['next'], ['throw', 'declined'], ['next', 3], ['next'],
        ['next', 70], ['next'], ['next']]);
    // A return waits for two suspended finally blocks, without evaluating the pending sum.
    drive('cancelled', [['next'], ['return', 'cancelled'], ['next'], ['next']]);
    // An exception during the inner audit skips its tail but still enters the outer release.
    drive('audit-failed', [['next'], ['next', 1], ['throw', 'audit-error'], ['next'], ['next']]);
    // A later return overrides the cancellation already waiting in the suspended audit.
    drive('replaced', [['next'], ['return', 'cancelled'], ['return', 'replaced'], ['next']]);
    return events;
}
