// Array.prototype.slice, splice and concat where a step meets guest code, as an order book does:
// an order list whose subclass makes the results (its species), a proxied ledger, a page of lines
// with a length getter, and the refusals of a species result that cannot take an element.
// Returns 0, or the number of the first check that failed.
class Orders extends Array {}

export function main() {
  const orders = Orders.from(["a1", "b2", "c3", "d4"]);
  const page = orders.slice(1, 3);
  if (!(page instanceof Orders) || page.join() !== "b2,c3" || page.length !== 2) return 1;

  let made = -1;
  const book = ["a1", "b2", "c3", "d4", "e5"];
  book.constructor = { [Symbol.species]: function (length) { made = length; } };
  const removed = book.splice(1, 2, "x", "y", "z");
  if (made !== 2 || removed[0] !== "b2" || removed[1] !== "c3" || removed.length !== 2) return 2;
  if (book.join() !== "a1,x,y,z,d4,e5") return 3;

  const merged = orders.concat(["e5"], "f6", { length: 1, 0: "g7", [Symbol.isConcatSpreadable]: true });
  if (!(merged instanceof Orders) || merged.join() !== "a1,b2,c3,d4,e5,f6,g7") return 4;

  // A proxied ledger: its traps run, and IsArray sees through it.
  const trapped = [];
  const ledger = new Proxy(["p1", "p2", "p3"], { get(target, key, receiver) { trapped.push(key); return Reflect.get(target, key, receiver); } });
  const tail = Array.prototype.slice.call(ledger, 1);
  if (!Array.isArray(tail) || tail.join() !== "p2,p3" || !trapped.includes("constructor") || !trapped.includes("length")) return 5;
  const queue = ["q1", "q2"];
  Array.prototype.splice.call(new Proxy(queue, {}), 0, 1);
  if (queue.join() !== "q2") return 6;

  // A length getter, and start and end that convert through valueOf.
  const lines = { get length() { return 3; }, 0: "l1", 1: "l2", 2: "l3" };
  const from = { valueOf() { return 1; } };
  if (Array.prototype.slice.call(lines, from).join() !== "l2,l3") return 7;
  if ([].concat(new Proxy(["r1", "r2"], {})).join() !== "r1,r2") return 8;

  // Refusals: a constructor that is no object, a species result that will not take an element.
  let failed = "";
  try { const bad = []; bad.constructor = 1; bad.slice(); } catch (error) { failed = error.name; }
  if (failed !== "TypeError") return 9;
  failed = "";
  try {
    const frozen = ["z1"];
    frozen.constructor = { [Symbol.species]: function () { return Object.freeze({}); } };
    frozen.slice();
  } catch (error) { failed = error.name; }
  if (failed !== "TypeError") return 10;

  // flat on a Proxy order reads through its traps in the spec's order; a species result takes the
  // lines; one that will not take an element is a TypeError; nesting is bounded only by memory.
  const reads = [];
  const traced = { get(t, p, r) { reads.push("get " + String(p)); return Reflect.get(t, p, r); },
    has(t, p) { reads.push("has " + String(p)); return Reflect.has(t, p); } };
  const bundle = new Proxy(["b1", "b2"], traced);
  const order = new Proxy(["o1", ["o2", ["o3"]], bundle], traced);
  if (Array.prototype.flat.call(order, 2).join() !== "o1,o2,o3,b1,b2") return 12;
  if (reads.join() !== "get length,get constructor,has 0,get 0,has 1,get 1,has 2,get 2,get length,has 0,get 0,has 1,get 1") return 13;
  const flatLines = Orders.of(Orders.of("f1", "f2"), "f3").flat();
  if (!(flatLines instanceof Orders) || flatLines.join() !== "f1,f2,f3") return 14;
  failed = "";
  try {
    const sealed = [["s1"]];
    sealed.constructor = { [Symbol.species]: function () { Object.preventExtensions(this); } };
    sealed.flat();
  } catch (error) { failed = error.name; }
  if (failed !== "TypeError") return 15;
  let nested = ["deep"];
  for (let level = 0; level < 3000; ++level) nested = [nested];
  if (nested.flat(Infinity).join() !== "deep" || nested.flat(2999).length !== 1 || !Array.isArray(nested.flat(2998)[0])) return 16;

  // concat reads an item's index getter once, in order; Array.of on a non-constructor makes an Array.
  const priced = [];
  const cart = ["c1"];
  Object.defineProperty(cart, 1, { get() { priced.push("c2"); return "c2"; }, enumerable: true, configurable: true });
  if (["c0"].concat(cart, "c3").join() !== "c0,c1,c2,c3" || priced.join() !== "c2") return 17;
  const listed = Array.of.call((sku) => sku, "a1", "a2");
  if (!Array.isArray(listed) || listed.join() !== "a1,a2" || Array.of.call(Math.max.bind(null), 7)[0] !== 7) return 18;

  // A long copy takes several bounded steps.
  const many = Orders.from({ length: 3000 }, (_, index) => index);
  if (many.slice(1).length !== 2999 || many.concat(many).length !== 6000 || many.concat(many)[5999] !== 2999) return 11;
  return 0;
}
