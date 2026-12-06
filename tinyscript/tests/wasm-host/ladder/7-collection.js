// The top level fills the heap past what makes the next export's call collect (16 MiB of short-lived
// orders), keeping every hundredth one in a module binding; main then reads the kept orders, which
// the collection between the two calls had to keep, and makes more.
const kept = [];
for (let i = 0; i < 200000; i++) {
    const order = { id: i, lines: [{ sku: `sku-${i % 97}`, quantity: i % 7 }], note: 'order ' + i };
    if (i % 100 === 0) kept.push(order);
}

export function main() {
    let quantity = 0;
    let skus = 0;
    for (const order of kept) {
        quantity += order.lines[0].quantity;
        skus += order.lines[0].sku.length + order.note.length;
    }
    const fresh = [];
    for (let i = 0; i < 1000; i++) fresh.push({ id: i, total: i * 3 });
    return { orders: kept.length, quantity, skus, last: kept[kept.length - 1].id, fresh: fresh[999].total };
}
