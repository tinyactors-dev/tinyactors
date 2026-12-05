// Closures in parameter defaults, and defaults that name another parameter.
function total(order, price = () => order.quantity * order.unit, fee = function () { return order.fee; }) {
    return price() + fee();
}
function priced(order, discount = () => { order.unit -= 1; }) {
    discount();
    return order.unit;
}
function shipping(region, zone = region) { return zone; }
function line({ sku, label = () => sku + "!" }) { return label(); }
function first([item, copy = () => item]) { item = "changed"; return copy(); }
const checkout = { pay(amount = 4, tip = () => amount + 1) { return tip(); } };
class Cart {
    constructor(items, count = () => items.length) { this.count = count(); }
    *each(items, step = (item) => item * 2) { for (const item of items) yield step(item); }
}
const quote = (base, tax = (rate) => base * rate) => tax(2);
export function main() {
    if (total({ quantity: 2, unit: 3, fee: 1 }) !== 7) return 1;
    if (priced({ unit: 5 }) !== 4) return 2;
    if (shipping("eu") !== "eu" || shipping("eu", "us") !== "us") return 3;
    if (line({ sku: "a1" }) !== "a1!") return 4;
    if (first(["kept"]) !== "changed") return 5;
    if (checkout.pay() !== 5 || checkout.pay(1) !== 2) return 6;
    if (new Cart([1, 2, 3]).count !== 3) return 7;
    const doubled = [...new Cart([]).each([1, 2])];
    if (doubled.length !== 2 || doubled[1] !== 4) return 8;
    if (quote(3) !== 6) return 9;
    return 0;
}
