// An arrow's this is its function's (10.2.1.2): read through a cell its closure captures; in a
// derived constructor the constructor's own this cell, so a read before super() throws.
class Order {
    constructor(total) { this.total = total; }
    read() { const get = () => this.total; return get(); }
    nested() { const outer = () => () => this.total * 2; return outer()(); }
    each(items) { return items.map((item) => item + this.total).join(","); }
}
class Refund extends Order {
    constructor(total) {
        const early = () => this.total;
        let caught = false;
        try { early(); } catch (error) { caught = error instanceof ReferenceError; }
        super(total);
        this.caught = caught;
        this.later = early();
    }
}
class Ticket { id = 3; handler = () => this.id; }
function detached() { const get = () => this; return get() === undefined; }
export function main() {
    const order = new Order(4);
    if (order.read() !== 4 || order.nested() !== 8) return 1;
    if (order.each([1, 2]) !== "5,6") return 2;
    const refund = new Refund(7);
    if (!refund.caught || refund.later !== 7) return 3;
    if (!detached()) return 4;
    const handler = new Ticket().handler;
    if (handler() !== 3) return 5;
    return 0;
}
