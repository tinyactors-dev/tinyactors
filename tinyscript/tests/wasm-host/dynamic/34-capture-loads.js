// Capture lookups may be delayed past allocation and into a conditional arm. Binding reads,
// writes and TDZ checks stay where they were, including cells used only by descendants or eval.
function receipt(initial) {
    let total = initial;
    return {
        read(flag) {
            const orders = Array.from({ length: 24 }, (_, id) => ({ id, total: id * 3 }));
            if (!flag) return orders.length;
            return total;
        },
        write(value) { total = value; },
        descendant(flag) {
            if (flag) return () => total;
            return () => -1;
        },
        evaluate(value) { eval('total = value'); },
        *deferred() {
            yield 'pending';
            return total;
        },
        sum(count) {
            let sum = 0;
            for (let index = 0; index < count; ++index) sum += total;
            return sum;
        }
    };
}

export function main() {
    const order = receipt(7);
    const skipped = order.read(false);
    const first = order.read(true);
    const child = order.descendant(true);
    const other = order.descendant(false);
    const iterator = order.deferred();
    const paused = iterator.next().value;
    order.write(11);
    const mutated = child();
    order.evaluate(13);
    const evaluated = child();
    const resumed = iterator.next().value;
    const probe = () => pending;
    let caught = false;
    try { probe(); } catch (error) { caught = error instanceof ReferenceError; }
    let pending = 17;
    return [skipped, first, mutated, evaluated, resumed, order.sum(3), other(), paused, caught, probe()];
}
