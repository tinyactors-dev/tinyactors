// Classes lowered from the tree: declarations and expressions, constructors, methods, accessors,
// static methods, this, new and instanceof.
export function main() {
    class Order {
        constructor(total) { this.total = total; }
        amount() { return this.total; }
        get doubled() { return this.total * 2; }
        set doubled(value) { this.total = value / 2; }
        static kind() { return "order"; }
        'quoted'() { return 5; }
    }
    const order = new Order(10);
    if (order.amount() !== 10) return 1;
    if (order.doubled !== 20) return 2;
    order.doubled = 8;
    if (order.total !== 4) return 3;
    if (Order.kind() !== "order" || order.quoted() !== 5) return 4;
    class Refund {}
    if (!(order instanceof Order) || new Refund() instanceof Order || !(new Refund() instanceof Refund)) return 5;
    const Payment = class Pay { self() { return Pay; } };
    if (new Payment().self() !== Payment || Payment.name !== "Pay") return 6;
    let refused = 0;
    try { Order(1); } catch (e) { if (e instanceof TypeError) refused++; }
    try { Refund(); } catch (e) { if (e instanceof TypeError) refused++; }
    if (refused !== 2) return 7;
    if (Order.prototype.constructor !== Order || Order.length !== 1) return 8;
    const Ticket = class {
        constructor(subject) { this.subject = subject; }
        static open(subject) { return new this(subject); }
    };
    if (Ticket.open("login").subject !== "login" || Ticket.name !== "Ticket") return 9;
    function Session(user) { this.user = user; }
    if (!(new Session("ada") instanceof Session)) return 10;
    return 0;
}
