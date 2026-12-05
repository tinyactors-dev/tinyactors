// Async generators from the tree: a class's @@asyncIterator and static async * methods, an object's
// async * method closed by break (its finally runs), and next and return called by hand.
const later = (v) => new Promise((r) => r(v));
class Feed {
  constructor(items) { this.items = items; }
  async *[Symbol.asyncIterator]() { for (const item of this.items) yield await later(item); }
  static async *range(n, step = 1) { for (let i = 0; i < n; i += step) yield i; }
}
const inbox = {
  async *drain(count) { try { while (count > 0) yield `msg-${count--}`; } finally { console.log("inbox closed"); } },
};
async function run() {
  const seen = [];
  for await (const item of new Feed(["a", "b"])) seen.push(item);
  for await (const i of Feed.range(5, 2)) seen.push(i);
  for await (const m of inbox.drain(3)) { seen.push(m); if (m === "msg-2") break; }
  const it = Feed.range(2);
  seen.push(JSON.stringify(await it.next()), JSON.stringify(await it.return(9)), JSON.stringify(await it.next()));
  console.log(seen.join(","));
}
run();
