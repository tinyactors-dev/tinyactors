interface LineItem { sku: number; unitPrice: number; quantity: number; }
interface Customer { tier: number; discountRate: number; }
interface Order { id: number; customer: Customer; items: LineItem[]; shipping: number; }

function makeOrder(id: number): Order {
    const tier = id % 3;
    const rate = tier === 2 ? 0.15 : tier === 1 ? 0.05 : 0;
    return {
        id: id,
        customer: { tier: tier, discountRate: rate },
        items: [
            { sku: id * 10 + 1, unitPrice: 12.5, quantity: (id % 5) + 1 },
            { sku: id * 10 + 2, unitPrice: 8.0, quantity: (id % 3) + 1 },
            { sku: id * 10 + 3, unitPrice: 4.25, quantity: 2 },
        ],
        shipping: tier === 2 ? 0 : 6.5,
    };
}

function lineSubtotal(items: readonly LineItem[]): number {
    let sum = 0;
    for (let i = 0; i < items.length; i++) {
        sum += items[i].unitPrice * items[i].quantity;
    }
    return sum;
}

function priceOrders(orders: Order[]): number {
    let grandTotal = 0;
    for (let i = 0; i < orders.length; i++) {
        const order = orders[i];
        const sub = lineSubtotal(order.items);
        const discount = sub * order.customer.discountRate;
        grandTotal += sub - discount + order.shipping;
    }
    return grandTotal;
}

export function main(): number {
    const batch: Order[] = [];
    for (let i = 0; i < 600; i++) {
        batch.push(makeOrder(i));
    }
    let total = 0;
    for (let r = 0; r < 10; r++) {
        total += priceOrders(batch);
    }
    for (let i = 0; i < 500; i++) {
        total += makeOrder(i).shipping;
    }
    return Math.round(total * 100);
}
