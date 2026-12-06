// Iterator.prototype's helpers on the iteration driver: an order's line items flow through lazy
// helpers and eager methods. Prints 0, or the number of the first check that failed.
function* lines() {
  yield { sku: "a1", qty: 2, price: 5 };
  yield { sku: "b2", qty: 0, price: 9 };
  yield { sku: "c3", qty: 1, price: 20 };
}

function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

// A hand-written iterator that counts its next and return calls.
function ledger(values) {
  const log = { next: 0, returned: 0 };
  const iterator = {
    __proto__: Iterator.prototype,
    next() { log.next++; return log.next <= values.length ? { value: values[log.next - 1], done: false } : { value: undefined, done: true }; },
    return() { log.returned++; return {}; },
  };
  return { iterator, log };
}

function main() {
  const totals = lines().filter((line) => line.qty > 0).map((line, index) => index + ":" + line.qty * line.price).toArray();
  if (totals.join() !== "0:10,1:20") return 1;
  if (lines().reduce((sum, line) => sum + line.qty, 0) !== 3 || lines().map((line) => line.price).reduce((a, b) => a + b) !== 34) return 2;
  if (!lines().some((line) => line.qty === 0) || lines().every((line) => line.qty > 0) || lines().find((line) => line.price > 8).sku !== "b2") return 3;
  const seen = [];
  lines().forEach((line, index) => seen.push(index + line.sku));
  if (seen.join() !== "0a1,1b2,2c3") return 4;
  if ([1, 2, 3, 4, 5].values().drop(1).take(3).toArray().join() !== "2,3,4") return 5;
  if ([["a", "b"], "cd"].values().flatMap((part) => typeof part === "string" ? [part] : part).toArray().join() !== "a,b,cd") return 6;
  // Laziness: nothing is read before next, and a helper is an Iterator Helper.
  const watched = ledger([1, 2, 3]);
  const doubled = watched.iterator.map((value) => value * 2);
  if (watched.log.next !== 0 || Object.prototype.toString.call(doubled) !== "[object Iterator Helper]") return 7;
  if (doubled.next().value !== 2 || watched.log.next !== 1) return 8;
  // return closes the underlying iterator once, and the helper is done after it.
  const result = doubled.return();
  if (!result.done || watched.log.returned !== 1 || !doubled.next().done || watched.log.returned !== 1) return 9;
  // take closes the underlying iterator when its limit is reached; find and some close it on an answer.
  const taken = ledger([1, 2, 3]);
  if (taken.iterator.take(1).toArray().join() !== "1" || taken.log.returned !== 1) return 10;
  const found = ledger([1, 2, 3]);
  if (found.iterator.find((value) => value === 2) !== 2 || found.log.returned !== 1 || found.log.next !== 2) return 11;
  // A callback that throws closes the iterator; a refused argument closes it before anything is read.
  const failing = ledger([1, 2]);
  if (!throws(RangeError, () => failing.iterator.forEach(() => { throw new RangeError("stop"); })) || failing.log.returned !== 1) return 12;
  const refused = ledger([1]);
  if (!throws(TypeError, () => refused.iterator.map(1)) || refused.log.returned !== 1 || refused.log.next !== 0) return 13;
  if (!throws(RangeError, () => ledger([]).iterator.take(-1)) || !throws(TypeError, () => [].values().reduce((a, b) => a))) return 14;
  // A helper's next while it runs is a TypeError.
  let helper;
  helper = [1].values().map(() => helper.next());
  if (!throws(TypeError, () => helper.next())) return 15;
  if (typeof Iterator.prototype.map !== "function" || Iterator.prototype.toArray.length !== 0 || Iterator.prototype.flatMap.name !== "flatMap") return 16;
  const helperProto = Object.getPrototypeOf([1].values().map((x) => x));
  if (helperProto.next.name !== "next" || helperProto.next.length !== 0 || helperProto.return.name !== "return" || helperProto.return.length !== 0) return 17;
  return 0;
}

console.log(main());
