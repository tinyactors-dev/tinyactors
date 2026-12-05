// A class declaration's name inside the class (15.7.14): an immutable binding of its own, which the
// methods, fields and static blocks see whatever the outer binding is assigned, and which is in its
// dead zone while the heritage and the computed keys are evaluated.
class Invoice {
    static draft() { return new Invoice(); }
    total() { return 12; }
}
export function main() {
    class Order {
        static create() { return new Order(); }
        static kind = Order.name;
        static { this.self = Order; }
        same(other) { return other === Order; }
    }
    let Current = Order;
    Order = null;
    const order = Current.create();
    if (!(order instanceof Current) || !order.same(Current)) return 1;
    if (Current.kind !== "Order" || Current.self !== Current) return 2;
    try {
        class Refund { [Refund] = 1; }
        return 3;
    } catch (error) {
        if (!(error instanceof ReferenceError)) return 4;
    }
    try {
        class Payment extends Payment {}
        return 5;
    } catch (error) {
        if (!(error instanceof ReferenceError)) return 6;
    }
    return Invoice.draft().total() === 12 ? 0 : 7;
}
