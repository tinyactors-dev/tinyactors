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
  // Iterator.from: an Iterator is returned as it is, any other iterator is wrapped, a string iterates.
  const plain = { i: 0, next() { return this.i < 2 ? { value: this.i++, done: false } : { value: undefined, done: true }; } };
  const wrapped = Iterator.from(plain);
  const generator = lines();
  if (Iterator.from(generator) !== generator || !(wrapped instanceof Iterator) || wrapped.map((v) => v * 10).toArray().join() !== "0,10") return 17;
  if (Iterator.from("ab").toArray().join() !== "a,b" || !throws(TypeError, () => Iterator.from(5))) return 18;
  if (!wrapped.return().done || Iterator.prototype.next !== undefined) return 19;
  // Iterator.concat: each item in turn; return closes the current one.
  if (Iterator.concat([1, 2], new Set([3]), lines().map((line) => line.sku)).toArray().join() !== "1,2,3,a1,b2,c3") return 20;
  const current = ledger([1, 2]);
  const joined = Iterator.concat([0], { [Symbol.iterator]() { return current.iterator; } });
  joined.next(); joined.next();
  if (!joined.return().done || current.log.returned !== 1 || !joined.next().done) return 21;
  if (!throws(TypeError, () => Iterator.concat(1)) || !throws(TypeError, () => Iterator.concat({}))) return 22;
  // join: the separator converted before next is read, nullish values as "", a throwing conversion closing the iterator.
  if (lines().map((line) => line.sku).join() !== "a1,b2,c3" || lines().map((line) => line.qty).join(" + ") !== "2 + 0 + 1") return 23;
  if ([1, null, undefined, { toString() { return "x"; } }].values().join({ toString() { return "|"; } }) !== "1|||x" || [].values().join() !== "") return 24;
  const priced = ledger([{ toString() { throw new RangeError("no price"); } }]);
  if (!throws(RangeError, () => priced.iterator.join()) || priced.log.returned !== 1) return 25;
  const unread = ledger([1]);
  if (!throws(TypeError, () => unread.iterator.join(Symbol())) || unread.log.next !== 0 || unread.log.returned !== 1) return 26;
  // includes: SameValueZero after the skipped values, closing on a match; skippedElements is never converted.
  const stock = ledger([NaN, -0, "a1", "c3"]);
  if (!stock.iterator.includes(0) || stock.log.next !== 2 || stock.log.returned !== 1 || lines().map((line) => line.sku).includes("a1", 1)) return 27;
  const unchecked = ledger([1]);
  if (!throws(TypeError, () => unchecked.iterator.includes(1, "1")) || !throws(RangeError, () => unchecked.iterator.includes(1, -1)) ||
      unchecked.log.next !== 0 || unchecked.log.returned !== 2 || ![NaN].values().includes(NaN, 0)) return 28;
  // chunks and windows: fresh arrays, a partial last chunk, windows' undersized; sizes are never converted.
  const skus = () => lines().map((line) => line.sku);
  if (JSON.stringify(skus().chunks(2).toArray()) !== JSON.stringify([["a1", "b2"], ["c3"]])) return 29;
  const sliding = skus().windows(2).toArray();
  if (JSON.stringify(sliding) !== JSON.stringify([["a1", "b2"], ["b2", "c3"]]) || sliding[0] === sliding[1]) return 30;
  if (skus().windows(4).toArray().length !== 0 || skus().windows(4, "allow-partial").toArray()[0].length !== 3) return 31;
  const sized = ledger([1]);
  if (!throws(TypeError, () => sized.iterator.chunks(Infinity)) || !throws(RangeError, () => sized.iterator.windows(0)) ||
      !throws(TypeError, () => sized.iterator.windows(1, "partial")) || sized.log.next !== 0 || sized.log.returned !== 3) return 32;
  // zip: shortest closes the longer iterator; longest pads; strict refuses unequal lengths, closing the rest.
  const prices = ledger([5, 9, 20]);
  if (JSON.stringify(Iterator.zip([skus(), prices.iterator]).toArray()) !== JSON.stringify([["a1", 5], ["b2", 9], ["c3", 20]])) return 33;
  const longer = ledger([5, 9, 20, 7]);
  if (Iterator.zip([skus(), longer.iterator]).toArray().length !== 3 || longer.log.returned !== 1) return 34;
  const padded = Iterator.zip([["a1"], [5, 9]], { mode: "longest", padding: ["?"] }).toArray();
  if (JSON.stringify(padded) !== JSON.stringify([["a1", 5], ["?", 9]]) || padded[0] === padded[1]) return 35;
  const uneven = ledger([5, 9]);
  if (!throws(TypeError, () => Iterator.zip([["a1"], uneven.iterator], { mode: "strict" }).toArray()) || uneven.log.returned !== 1) return 36;
  // zipKeyed: objects with a null prototype, keyed by the enumerable own properties that are not undefined.
  const rows = Iterator.zipKeyed({ sku: skus(), qty: [2, 0], note: undefined }).toArray();
  if (JSON.stringify(rows) !== JSON.stringify([{ sku: "a1", qty: 2 }, { sku: "b2", qty: 0 }]) || Object.getPrototypeOf(rows[0]) !== null) return 37;
  const early = ledger([1, 2]);
  const zipped = Iterator.zip([early.iterator, [3]]);
  if (zipped.return().done !== true || early.log.returned !== 1 || zipped.next().done !== true || early.log.next !== 0) return 38;
  // @@dispose: the iterator's return, called with no arguments; undefined answered.
  const disposed = ledger([1]);
  if (disposed.iterator[Symbol.dispose]() !== undefined || disposed.log.returned !== 1 || [].values()[Symbol.dispose]() !== undefined) return 39;
  return 0;
}

console.log(main());
