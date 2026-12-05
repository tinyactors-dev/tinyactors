// TypeScript's this parameter types the receiver and is erased (tsc's emit drops it): a function's, a
// method's, a getter's; length counts the parameters after it.
interface Ledger { total: number; }
function credit(this: Ledger, amount: number, fee = 1): number { return this.total + amount - fee; }
function describe(this: Ledger): string { return `total ${this.total}`; }
const account = { total: 40, credit, describe, get doubled(this: Ledger) { return this.total * 2; } };
class Cart { items = 3; count(this: Cart, extra: number) { return this.items + extra; } }
console.log(account.credit(5), credit.length, account.describe(), account.doubled, new Cart().count(2));
