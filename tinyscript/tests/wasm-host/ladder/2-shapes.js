// Records with shapes: an order's lines, read and written through their fields.
function line(sku, quantity, price) { return { sku, quantity, price, total: 0 }; }

export function main() {
    const order = { id: 7, region: "eu", lines: [] };
    for (let i = 0; i < 5; i++) order.lines.push(line(`sku-${i}`, i + 1, 100 + i * 25));
    let gross = 0;
    for (const item of order.lines) {
        item.total = item.quantity * item.price;
        gross += item.total;
    }
    order.gross = gross;
    order.discounted = gross > 1000;
    return order;
}
