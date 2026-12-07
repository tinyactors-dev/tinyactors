// One call of main makes more orders than the runtime's heap holds at once, while its locals, the
// operand stack below a call and a callback's frames hold the ones it still needs: the runtime
// collects in the middle of the call, and finds them through the module's shadow stack.
function lines(order, count) {
    const made = [];
    for (let i = 0; i < count; i++) made.push({ sku: `sku-${order}-${i}`, quantity: i % 3 });
    return made;
}

function total(order) {
    return order.lines.reduce((sum, line) => sum + line.quantity + lines(order.id, 4).length, 0);
}

export function main() {
    const first = { id: -1, lines: lines(-1, 3), note: 'kept' };
    let previous = first;
    let quantity = 0;
    for (let id = 0; id < 3000; id++) {
        const order = { id, lines: lines(id, 2000), previous };
        quantity += order.lines.length + total({ id, lines: order.lines.slice(0, 5) }) + previous.lines.length;
        previous = { id, lines: lines(id, 2) };
    }
    return { quantity, first: first.note, sku: first.lines[2].sku, last: previous.lines[1].sku };
}
