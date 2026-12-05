// new.target from the tree (13.3.12): undefined on a call, the constructor on new; in a class
// constructor the class new named, a subclass's through super(); an arrow's is its function's.
function Account() { if (new.target !== Account) throw 7; }
function plain() { return new.target === undefined; }
function Ledger() { const outer = () => () => new.target; this.target = outer()(); }
class Order { constructor() { this.kind = new.target.name; const read = () => new.target; this.same = read() === new.target; } }
class Refund extends Order { constructor() { const early = () => new.target; super(); this.early = early() === Refund; } }
class Cart { total() { return new.target === undefined; } }
export function main() {
    if (!plain()) return 1;
    const stored = plain;
    if (!stored()) return 2;
    new Account();
    let thrown = 0;
    try { Account(); } catch (error) { thrown = error; }
    if (thrown !== 7) return 3;
    if (new Ledger().target !== Ledger) return 4;
    const order = new Order(), refund = new Refund();
    if (order.kind !== "Order" || !order.same) return 5;
    if (refund.kind !== "Refund" || !refund.same || !refund.early) return 6;
    if (!new Cart().total()) return 7;
    return 0;
}
