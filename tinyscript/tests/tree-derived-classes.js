// Derived classes lowered from the tree: extends, super() and its this, super.name and super.name().
function plain() {
    class Payment {
        constructor(amount) { this.amount = amount; }
        total() { return this.amount; }
    }
    class CardPayment extends Payment {
        constructor(amount, fee) { super(amount); this.fee = fee; }
    }
    class Refund extends Payment {}
    const card = new CardPayment(10, 2);
    if (card.total() !== 10 || card.fee !== 2) return 1;
    if (!(card instanceof Payment) || !(card instanceof CardPayment)) return 2;
    const refund = new Refund(7);
    if (refund.total() !== 7 || !(refund instanceof Refund)) return 3;
    class Early extends Payment { constructor() { this.x = 1; super(1); } }
    let caught = 0;
    try { new Early(); } catch (e) { if (e instanceof ReferenceError) caught++; }
    class Twice extends Payment { constructor() { super(1); super(2); } }
    try { new Twice(); } catch (e) { if (e instanceof ReferenceError) caught++; }
    class None extends Payment { constructor() { } }
    try { new None(); } catch (e) { if (e instanceof ReferenceError) caught++; }
    if (caught !== 3) return 4;
    class Other extends Payment { constructor() { super(3); const o = new Map(); return o; } }
    if (!(new Other() instanceof Map)) return 5;
    class Bare extends null {}
    if (typeof Bare !== "function") return 6;
    return 0;
}

function members() {
    class Payment {
        constructor(amount) { this.amount = amount; }
        describe(prefix) { return prefix + this.amount; }
        get label() { return "payment " + this.amount; }
        static kind() { return "payment"; }
    }
    class CardPayment extends Payment {
        describe(prefix) { return super.describe(prefix) + " by card"; }
        get label() { return super.label + "!"; }
        static kind() { return "card " + super.kind(); }
        amountOf() { return super.amount; }
    }
    const card = new CardPayment(10);
    if (card.describe("$") !== "$10 by card") return 1;
    if (card.label !== "payment 10!") return 2;
    if (CardPayment.kind() !== "card payment") return 3;
    if (card.amountOf() !== undefined) return 4;
    return 0;
}

export function main() {
    const failed = plain();
    return failed !== 0 ? failed : members() === 0 ? 0 : 10 + members();
}
