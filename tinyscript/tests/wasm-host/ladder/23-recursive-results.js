// Inferred recursive results need speculative emission to roll back completely on both targets.
function orderHistory(count) {
    const order = {};
    if (count > 0) order.previous = orderHistory(count - 1);
    return order;
}

function orderLines(count) {
    if (count > 0) {
        const previous = orderLines(count - 1);
        return [previous, count];
    }
    return "placed";
}

function shipment(count) {
    if (count > 0) return { payment: payment(count - 1) };
    return 1;
}

function payment(count) {
    return { shipment: shipment(count) };
}

function orderLabel(count) {
    if (count === 0) return "order";
    return orderLabel(count - 1) + count;
}

export function main() {
    return JSON.stringify(orderHistory(2)) === '{"previous":{"previous":{}}}' &&
        JSON.stringify(orderLines(2)) === '[["placed",1],2]' &&
        JSON.stringify(shipment(2)) === '{"payment":{"shipment":{"payment":{"shipment":1}}}}' &&
        orderLabel(3) === "order123" ? 0 : 1;
}
