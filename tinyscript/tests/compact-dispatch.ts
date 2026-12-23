function adjusted(amount: number) { return amount + 1; }

export function main() {
    const effects = [];
    const order = {
        id: "order-7",
        get submit() {
            effects.push("callee");
            return function (...items) {
                effects.push(this.id);
                return [arguments.length, ...items].join(":");
            };
        }
    };
    const argument = (value) => { effects.push(value); return value; };
    const zero = order.submit();
    const one = order.submit(argument("a"));
    const full = order.submit(argument("b"), argument("c"), argument("d"));
    const spread = order.submit(...["e", "f"]);
    let dynamic: any = "4";
    const guarded = adjusted(dynamic);
    dynamic = 4;
    const fast = adjusted(dynamic);
    const converted = +{valueOf() { effects.push("convert"); return 9; }};
    const mapped = [2, 3].map(value => value * 2).join(":");
    const sorted = [3, 1, 2].sort((left, right) => left - right).join(":");
    function* payment() { return order.submit(yield "pending"); }
    const pending = payment();
    const first = pending.next();
    const last = pending.next("paid");
    class Payment { constructor(amount) { this.amount = amount; } }
    const paymentObject = new Payment(12);
    const key = "Invoice";
    class Ledger { [key] = class { static label = this.name; }; }
    const ledger = new Ledger();
    return [zero, one, full, spread, guarded, fast, converted, mapped, sorted,
        first.value, last.value, last.done, paymentObject.amount,
        ledger[key].name, ledger[key].label, effects.join(",")].join("|");
}
