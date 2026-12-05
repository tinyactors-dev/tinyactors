// Private names (15.7.1, 15.7.14): fields, methods and accessors, instance and static, each class
// evaluation's own; a method's brand checked on its receiver; #x in o; a derived class's own names.
class Ledger {
    static #opened = 0;
    #entries = [];
    constructor() { Ledger.#opened += 1; }
    record(amount) { this.#entries.push(amount); return this; }
    get #sum() { let total = 0; for (const entry of this.#entries) total += entry; return total; }
    total() { return this.#sum; }
    static opened() { return Ledger.#opened; }
}
export function main() {
    class Account {
        #balance = 0;
        static #count = 0;
        #label = function () { return "account"; };
        constructor() { Account.#count += 1; }
        deposit(amount) { this.#check(amount); this.#balance += amount; return this.#balance; }
        #check(amount) { if (amount <= 0) throw new RangeError("not a deposit"); }
        get #total() { return this.#balance; }
        set #total(value) { this.#balance = value; }
        reset() { this.#total = 0; return this.#total; }
        rename() { this.#check = null; }
        static count() { return Account.#count; }
        static #kind() { return "account"; }
        static kind() { return Account.#kind(); }
        static isAccount(value) { return #balance in value; }
        static label(account) { return account.#label.name + ":" + account.#label(); }
    }
    class Savings extends Account {
        #rate;
        constructor(rate) { super(); this.#rate = rate; }
        interest() { return this.deposit(1) * this.#rate; }
        static rate(value) { return value.#rate; }
    }
    const account = new Account();
    if (account.deposit(5) !== 5 || account.deposit(7) !== 12 || account.reset() !== 0) return 1;
    if (Account.count() !== 1 || Account.kind() !== "account") return 2;
    if (!Account.isAccount(account) || Account.isAccount(new Ledger())) return 3;
    if (Account.label(account) !== "#label:account") return 4;
    try { account.deposit(-1); return 5; } catch (error) { if (!(error instanceof RangeError)) return 6; }
    try { account.rename(); return 7; } catch (error) { if (!(error instanceof TypeError)) return 8; }
    try { Account.prototype.deposit.call(new Ledger(), 1); return 9; } catch (error) { if (!(error instanceof TypeError)) return 10; }
    try { Account.isAccount(3); return 11; } catch (error) { if (!(error instanceof TypeError)) return 12; }
    const savings = new Savings(3);
    if (savings.interest() !== 3 || Savings.rate(savings) !== 3 || !Account.isAccount(savings)) return 13;
    try { Savings.rate(account); return 14; } catch (error) { if (!(error instanceof TypeError)) return 15; }
    // Each evaluation of a class makes its names anew.
    const make = () => class Token { #id = 1; static id(token) { return token.#id; } };
    const First = make(), Second = make();
    try { First.id(new Second()); return 16; } catch (error) { if (!(error instanceof TypeError)) return 17; }
    if (First.id(new First()) !== 1) return 18;
    // An inner class reads its outer class's names.
    class Outer {
        #secret = 42;
        reveal() { class Inner { read(outer) { return outer.#secret; } } return new Inner().read(this); }
    }
    if (new Outer().reveal() !== 42) return 19;
    const ledger = new Ledger().record(2).record(3);
    if (ledger.total() !== 5 || Ledger.opened() !== 3) return 20;
    return 0;
}
