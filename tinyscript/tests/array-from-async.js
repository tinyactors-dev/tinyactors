// Array.fromAsync as an order import reads its lines: from an async generator of pages, from a sync
// list of pending lookups (each awaited), and from an array-like of prices; the mapper's result
// awaited; a failing mapper closing the feed; a subclass constructor making the result.
// Returns 0, or the number of the first check that failed.
async function* pages() {
  yield { sku: "a1", qty: 2 };
  await null;
  yield { sku: "b2", qty: 0 };
}

export async function main() {
  const lines = Array.fromAsync(pages());
  if (!(lines instanceof Promise)) return 1;
  const read = await lines;
  if (!Array.isArray(read) || read.map((line) => line.sku).join() !== "a1,b2") return 2;

  const lookups = [Promise.resolve("a1"), "b2", { then(resolve) { resolve("c3"); } }];
  if ((await Array.fromAsync(lookups)).join() !== "a1,b2,c3") return 3;

  const prices = { length: 2, 0: 5, 1: Promise.resolve(9) };
  if ((await Array.fromAsync(prices, async (price, index) => price * 10 + index)).join() !== "50,91") return 4;

  // A mapper's throw closes the iterator and rejects the promise.
  let closed = 0;
  const feed = { [Symbol.iterator]() { return { next: () => ({ value: 1, done: false }), return() { closed++; return {}; } }; } };
  let failed = "";
  try { await Array.fromAsync(feed, () => { throw new RangeError("bad line"); }); } catch (error) { failed = error.name; }
  if (failed !== "RangeError" || closed !== 1) return 5;

  // A rejected value of a sync iterator closes it too.
  closed = 0;
  const rejected = { [Symbol.iterator]() { return { next: () => ({ value: Promise.reject(new TypeError("lost")), done: false }), return() { closed++; return {}; } }; } };
  failed = "";
  try { await Array.fromAsync(rejected); } catch (error) { failed = error.name; }
  if (failed !== "TypeError" || closed !== 1) return 6;

  // Refusals reject; they never throw.
  const refused = Array.fromAsync([], 5);
  if (!(refused instanceof Promise)) return 7;
  failed = "";
  try { await refused; } catch (error) { failed = error.name; }
  if (failed !== "TypeError") return 8;

  class Ledger { constructor() { this.made = true; } }
  const ledger = await Array.fromAsync.call(Ledger, pages());
  if (!(ledger instanceof Ledger) || ledger.length !== 2 || ledger[1].sku !== "b2" || Array.fromAsync.length !== 1) return 9;
  return 0;
}
