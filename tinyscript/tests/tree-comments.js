// Comments the parser keeps inside an expression's node: before an object member, before a pair's
// value, before an assignment's right side (a node of its own around the expression), before a
// conditional's arm and a returned value. Each in a function the tree lowering takes.
function returned(order) {
    return /* the order itself */ order;
}

export function main() {
    const order = { /* identity */ id: 7, total: /* cents */ 1250 };
    if (order.id !== 7 || order.total !== 1250) return 1;
    const line = {
        // the product
        sku: "A-12",
        quantity: 2, // two of them
    };
    if (line.sku !== "A-12" || line.quantity !== 2) return 2;
    let status = /* until paid */ "open";
    status = /* paid now */ "paid";
    if (status !== "paid") return 3;
    order.total = /* after the discount */ 1000;
    if (order.total !== 1000) return 4;
    const fee = order.total > 500 ? /* free */ 0 : 99;
    if (fee !== 0) return 5;
    if (returned(order) !== order) return 6;
    return 0;
}
