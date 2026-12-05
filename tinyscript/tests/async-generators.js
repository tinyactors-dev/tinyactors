// Async generators: a page of orders fetched lazily, each yield awaited, consumed by for await;
// next's promises queue, return and throw resume a suspended body, a rejection is caught.
const log = [];
async function* pages(customer) {
  try {
    for (let page = 1; page <= 2; page++) {
      const orders = await Promise.resolve([customer + "-" + page + "a", customer + "-" + page + "b"]);
      for (const order of orders) yield order;
    }
  } finally {
    log.push("released " + customer);
  }
  return "end";
}
async function* refunds() {
  try { yield "pending"; } catch (error) { yield "retry " + error.message; }
}
async function main() {
  for await (const order of pages("c1")) log.push(order);
  const it = pages("c2");
  const [first, second] = await Promise.all([it.next(), it.next()]);
  log.push(first.value + "/" + second.value);
  log.push(JSON.stringify(await it.return("stop")));
  log.push(JSON.stringify(await it.next()));
  const refund = refunds();
  await refund.next();
  log.push((await refund.throw(new Error("timeout"))).value);
  try { await refunds().throw(new Error("early")); } catch (error) { log.push("rejected " + error.message); }
  log.push(Object.prototype.toString.call(it), it[Symbol.asyncIterator]() === it);
  return "done";
}
main().then((result) => { log.push(result); console.log(log.join(",")); });
