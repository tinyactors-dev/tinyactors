// Keep the receiver and method unknown at each call site, with fixed supplied
// counts. Native forwarding may grow the window; guest fallback must keep this
// and arguments.length, and omitted arguments must not expose stale lanes.
function zero(receiver, key) { return receiver[key](); }
function one(receiver, key, value) { return receiver[key](value); }
function two(receiver, key, first, second) { return receiver[key](first, second); }
function three(receiver, key, first, second, third) { return receiver[key](first, second, third); }

export function main() {
    const effects = [];
    const invoice = { id: "invoice-7", submit(...items) {
        return this.id + ":" + arguments.length + ":" + items.join(",");
    } };
    const results = [zero([4, 7], "pop"), one([4], "push", 9),
        two([1, 2, 3], "slice", 0, 2).join(":"),
        zero(invoice, "submit"), one(invoice, "submit", "paid"),
        two(invoice, "submit", "paid", "posted"),
        one(invoice.submit, "call", invoice),
        two(invoice.submit, "call", invoice, "forwarded")];
    const many = Array.from({length: 20}, (_, index) => index);
    results.push(two(invoice.submit, "apply", invoice, many));
    const list = { get length() { effects.push("length"); return 2; },
        get 0() { effects.push("first"); return "order-9"; },
        get 1() { effects.push("second"); return 42; } };
    function Payment(id, amount) { this.id = id; this.amount = amount; }
    const payment = two(Reflect, "construct", Payment, list);
    results.push(payment.id + ":" + payment.amount);
    const bound = Payment.bind(null);
    Object.defineProperty(Payment, Symbol.hasInstance, {value(value) {
        effects.push("instance:" + arguments.length);
        return value === undefined;
    }});
    results.push(zero(bound, Symbol.hasInstance));
    try { two([1, 2], "map", () => { throw "declined"; }, null); }
    catch (error) { results.push(error); }
    // A native's coercion reenters guest code, which itself makes a compact call.
    results.push(one(Math, "abs", {valueOf() { return -one([3], "push", 4); }}));
    results.push(two("payment", "slice", 1, 4), one(/pay/, "test", "payment"));
    function* receipt() { return two(invoice, "submit", yield "pending", "settled"); }
    const pending = receipt();
    results.push(pending.next().value, pending.next("paid").value);
    const key = "Invoice";
    class Ledger { [key] = class { static label = this.name; }; }
    results.push(new Ledger()[key].label, three(Math, "max", 4, 9, 6),
        three(Reflect, "apply", invoice.submit, invoice, ["batch", "posted"]), effects.join(","));
    return results.join("|");
}
