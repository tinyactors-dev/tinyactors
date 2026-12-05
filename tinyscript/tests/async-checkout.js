// Async functions from the tree (27.7): await in an expression, a loop, a try with finally, a
// rejected await caught, a parameter initializer that throws rejecting the promise, async arrows
// and methods, and the promise an async function gives its caller.
const later = (value) => new Promise((resolve) => resolve(value));
const fail = (message) => Promise.reject(new Error(message));
const trail = [];
async function charge(order) {
  let total = 0;
  for (const line of order.lines) total += (await later(line.price)) * line.quantity;
  if (total > order.limit) throw new RangeError(`limit ${total}`);
  return `${order.id} charged ${total}`;
}
async function settle(order) {
  try { return await charge(order); }
  catch (error) { return `${order.id} declined: ${error.message}`; }
  finally { trail.push(`closed ${order.id}`); }
}
async function refund(order, reason = missing()) { return `${order.id} refunded ${reason}`; }
function missing() { throw new TypeError("no reason"); }
const gateway = {
  fee: 2,
  async capture(amount) { const settled = await later(amount); return settled + this.fee; },
};
const retry = async (attempts) => {
  for (let n = 1; ; n++) {
    try { return `attempt ${n}: ${await (n < attempts ? fail("busy") : later("ok"))}`; }
    catch (error) { trail.push(`${error.message} ${n}`); }
  }
};
async function run() {
  console.log(await settle({id: "o1", limit: 100, lines: [{price: 10, quantity: 2}, {price: later(5), quantity: 1}]}));
  console.log(await settle({id: "o2", limit: 10, lines: [{price: 30, quantity: 1}]}));
  console.log(await refund({id: "o3"}).catch((error) => `${error.constructor.name} ${error.message}`));
  console.log(await gateway.capture(40), await retry(3));
  const prototype = Object.getPrototypeOf(charge);
  console.log(trail.join(","), prototype === Object.getPrototypeOf(retry), prototype === Object.getPrototypeOf(gateway.capture),
    prototype !== Function.prototype, charge({lines: [], limit: 0, id: "o4"}) instanceof Promise);
}
export function main() {
  run();
  return 0;
}
