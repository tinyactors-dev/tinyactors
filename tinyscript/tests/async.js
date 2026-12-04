// Async functions, arrows and methods (ECMA-262 27.7): await in many positions, rejections,
// thenables and parameters; jobs run after main returns, in the order V8 gives.
const log = [];
const later = (value) => new Promise((resolve) => resolve(value));
const refuse = (message) => Promise.reject(new Error(message));
class Cart {
  constructor(items) { this.items = items; }
  async total() {
    let sum = 0;
    for (const item of this.items) sum += await item.price;
    return sum;
  }
  static async open(items) { return new Cart(items); }
}
const shop = {
  async checkout(cart) {
    try {
      const total = await cart.total();
      if (total > 100) throw new RangeError("limit " + total);
      return "paid " + total;
    } catch (error) {
      return "declined: " + error.message;
    } finally {
      log.push("closed");
    }
  },
};
function makeSession(user) {
  let visits = 0;
  const touch = async () => { visits = visits + await later(1); return visits; };
  return { user, touch, async describe() { await touch(); return `${this.user}:${visits}:${arguments.length}`; } };
}
async function positions(order) {
  const {id, lines} = await later(order);
  const [first, ...rest] = await later(lines);
  const label = `${id}-${await later(first)}`;
  const record = {label, count: await later(rest.length), flags: [await later(true), false]};
  const pick = (await later(true)) ? await later("yes") : await later("no");
  let status = "none";
  switch (await later(2)) { case 1: status = "one"; break; case 2: status = "two"; break; }
  const sum = 1 + await later(2) * await later(10);
  return [label, record.count, record.flags[0], pick, status, sum].join(" ");
}
async function guarded() {
  try { return await refuse("payment declined"); }
  catch (error) { log.push("guard " + error.message); return "fallback"; }
  finally { log.push("guard finally"); }
}
async function adopt() { return later("adopted"); }
async function thenable() { return await { then(resolve) { resolve("thenable"); } }; }
async function poisoned() {
  const value = {};
  Object.defineProperty(value, "then", { get() { throw new Error("then getter"); } });
  try { await value; } catch (error) { return "caught " + error.message; }
}
const boom = () => { throw new Error("initializer"); };
async function initialized(amount = boom()) { return amount; }
async function recurse(n) { return n === 0 ? 0 : n + await recurse(n - 1); }
const failing = async function named() { throw new TypeError("bad card"); };
export function main() {
  Cart.open([{price: 30}, {price: later(12)}]).then((cart) => shop.checkout(cart)).then((v) => log.push(v));
  Cart.open([{price: 300}]).then((cart) => shop.checkout(cart)).then((v) => log.push(v));
  makeSession("ada").describe(1, 2).then((v) => log.push(v));
  positions({id: "o7", lines: [5, 6, 7]}).then((v) => log.push(v));
  guarded().then((v) => log.push(v));
  adopt().then((v) => log.push(v));
  thenable().then((v) => log.push(v));
  poisoned().then((v) => log.push(v));
  initialized().catch((e) => log.push("rejected " + e.message));
  recurse(4).then((v) => log.push("recurse " + v));
  failing().catch((e) => log.push("rejected " + e.constructor.name + " " + e.message));
  const prototype = Object.getPrototypeOf(failing);
  log.push([prototype === Object.getPrototypeOf(shop.checkout), Object.getPrototypeOf(prototype) === Function.prototype,
    prototype[Symbol.toStringTag], "prototype" in failing, failing.name, initialized.length,
    Object.getPrototypeOf(adopt()) === Promise.prototype].join(" "));
  try { new failing(); } catch (error) { log.push("new " + error.constructor.name); }
  let p = Promise.resolve();
  for (let k = 0; k < 40; k++) p = p.then(() => undefined);
  p.then(() => { console.log(log.join("\n")); });
  return 0;
}
