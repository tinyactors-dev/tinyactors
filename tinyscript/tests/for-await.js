// for await in an async function: a sync iterable's values awaited, an async iterable's
// results awaited, break closing it with an awaited return, a rejection thrown at the loop.
const log = [];
const orders = {
  [Symbol.asyncIterator]() {
    let count = 0;
    return {
      next() { count++; return Promise.resolve({ value: "order-" + count, done: count > 2 }); },
      return() { log.push("closed"); return Promise.resolve({ done: true }); },
    };
  },
};
async function payments() {
  for await (const amount of [10, Promise.resolve(20), 30]) log.push(amount);
  for await (let order of orders) log.push(order);
  for await (const order of orders) { log.push(order); break; }
  try {
    for await (const refund of [Promise.reject(new Error("declined"))]) log.push(refund);
  } catch (error) { log.push("caught " + error.message); }
  return "settled";
}
payments().then((result) => { log.push(result); console.log(log.join(",")); });
