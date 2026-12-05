// An arrow reads super's properties through its method's home object.
class Account {
    balance() { return 10; }
    get currency() { return this.code; }
    static kind() { return "account"; }
}
class Savings extends Account {
    constructor() { super(); this.code = "EUR"; }
    balance() { const plus = () => super.balance() + 1; return plus(); }
    label() { return (() => () => super.currency)()(); }
    later() { return () => super.balance(); }
    static kind() { return [1].map(() => super.kind())[0] + "!"; }
    interest = () => super.balance() * 2;
}
const order = { describe() { return (() => super.toString === Object.prototype.toString)(); } };
export function main() {
    const savings = new Savings();
    if (savings.balance() !== 11) return 1;
    if (savings.label() !== "EUR") return 2;
    if (savings.later()() !== 10) return 3;
    if (Savings.kind() !== "account!") return 4;
    if (savings.interest() !== 20) return 5;
    if (!order.describe()) return 6;
    return 0;
}
