// The combinators take their iterable through GetIterator: an array's own or replaced
// @@iterator is called, and an abrupt one rejects the combinator's promise.
class Declined extends Error {}
const orders = JSON.parse('[{"id": "a-1", "total": 40}, {"id": "a-2", "total": 15}]');
const totals = (list) => list.map((order) => Promise.resolve(order.total));
const poisoned = totals(orders);
Object.defineProperty(poisoned, Symbol.iterator, { get() { throw new Declined("no iterator"); } });
for (const name of ["all", "allSettled", "any", "race"])
  Promise[name](poisoned).then(() => console.log(name + " resolved"),
    (error) => console.log(name + " rejected " + String(error instanceof Declined)));
const firstOnly = totals(orders);
firstOnly[Symbol.iterator] = function* () { yield this[0]; };
Promise.all(firstOnly).then((values) => console.log("own iterator " + values.join(",")));
const original = Array.prototype[Symbol.iterator];
Array.prototype[Symbol.iterator] = function* () { yield "patched"; };
Promise.all(totals(orders)).then((values) => console.log("replaced " + values.join(",")));
Array.prototype[Symbol.iterator] = original;
Promise.all(totals(orders)).then((values) => console.log("restored " + values.join(",")));
let seen = "";
for (const order of orders) seen = seen + order.id + " ";
console.log("for-of " + seen.trim());
