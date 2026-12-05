// Spread arguments (13.3.8.1): in calls of values, methods and top-level functions, in new and in
// super(...), evaluated after the callee, with rest parameters on the other side.
const total = (...prices) => prices.reduce((sum, price) => sum + price, 0);
function line(item, quantity, price) { return `${quantity}x ${item} @ ${price}`; }
class Order {
  constructor(id, ...lines) { this.id = id; this.lines = lines; }
  describe(prefix, ...rest) { return `${prefix} ${this.id}: ${this.lines.length} lines ${rest.join("/")}`; }
}
const prices = [3, 4, 5];
const cart = new Set(["pen", "ink"]);
const order = new Order("o1", ...cart, "pad");
const log = [];
const tracked = { [Symbol.iterator]() { log.push("iterated"); return [1, 2][Symbol.iterator](); } };
const pick = () => { log.push("callee"); return total; };
console.log(total(...prices), total(1, ...prices, 10), total(...[]), line(..."ab", 7));
console.log(order.describe(...["order"], ...prices), order.lines.join(","));
console.log(pick()(...tracked), log.join(","));
console.log(Math.max(...prices), String(...[42]), [..."xy"].length);
class Payment { constructor(amount, currency = "EUR", ...notes) { this.text = `${amount} ${currency} ${notes.join("+")}`; } }
class Refund extends Payment { constructor(...args) { super(...args, "refund"); } }
class Charge extends Payment { constructor(amount, rest) { super(amount, ...rest); } }
console.log(new Refund(5).text, new Refund(7, "USD").text, new Charge(9, ["GBP", "a", "b"]).text);
