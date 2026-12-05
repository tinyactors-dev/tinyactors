// Guest calls go deeper than the executor's inline frames, and a call past the limit throws a
// RangeError the guest catches, after which the session runs on.
function chain(n) { return n === 0 ? 0 : 1 + chain(n - 1); }
let caught = "none";
function forever(n) { return forever(n + 1) + 1; }
try { forever(0); } catch (error) { caught = `${error instanceof RangeError} ${error.message}`; }
class Order { constructor(n) { this.previous = n ? new Order(n - 1) : null; } }
let order = new Order(1000), orders = 0;
while (order) { ++orders; order = order.previous; }
const totals = [1, 2, 3].map(function settle(x) { return x < 1200 ? settle(x + 1) : x; });
console.log(chain(64), chain(3500), caught, chain(100), orders, totals.join());
