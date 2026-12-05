// for await over a sync iterable steps as the async-from-sync iterator does (27.1.6.4): each value
// resolved as a promise (its constructor read), the step's promise awaited, in the order V8 gives;
// a value whose constructor throws rejects the step.
const log = [];
async function settle(orders) {
  log.push("pre");
  for await (const order of orders) log.push(`order ${order}`);
  log.push("post");
}
const paid = Promise.resolve("o1");
Object.defineProperty(paid, "constructor", { get() { log.push("constructor"); return Promise; } });
const broken = Promise.resolve("o3");
Object.defineProperty(broken, "constructor", { get() { throw new Error("no constructor"); } });
Promise.resolve().then(() => log.push("tick 1")).then(() => log.push("tick 2")).then(() => log.push("tick 3"))
  .then(() => log.push("tick 4")).then(() => log.push("tick 5")).then(() => console.log(log.join(",")));
settle([paid, "o2"]);
settle([broken]).catch((error) => log.push(`caught ${error.message}`));
