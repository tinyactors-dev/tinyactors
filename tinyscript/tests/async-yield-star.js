// yield* in async generators: a feed of orders gathered from warehouses, each its own async
// generator or a plain array; next's argument, return and throw reach the warehouse being read.
const log = [];
async function* warehouse(name) {
  try {
    const note = yield name + "-1";
    if (note) log.push(name + " got " + note);
    yield await Promise.resolve(name + "-2");
    return name + " done";
  } finally {
    log.push("closed " + name);
  }
}
async function* feed() {
  log.push(yield* warehouse("north"));
  yield* ["manual-1", Promise.resolve("manual-2")];
  try { yield* warehouse("south"); } catch (error) { log.push("south failed: " + error.message); }
  return "feed done";
}
async function* counter() {
  yield* { [Symbol.asyncIterator]() { let n = 0; return { next() { n++; return Promise.resolve({ value: n, done: n > 2 }); } }; } };
}
async function main() {
  const orders = feed();
  const seen = [];
  for (let i = 0; i < 4; i++) seen.push((await orders.next("note " + i)).value);
  log.push(seen.join(" "));
  await orders.next();
  log.push((await orders.throw(new Error("offline"))).value);
  const early = feed();
  await early.next();
  log.push(JSON.stringify(await early.return("cancelled")));
  const counted = [];
  for await (const n of counter()) counted.push(n);
  log.push(counted.join("+"));
  try { for await (const n of (async function* () { yield* 42; })()) log.push(n); } catch (error) { log.push(error.constructor.name); }
}
main().then(() => console.log(log.join(",")));
