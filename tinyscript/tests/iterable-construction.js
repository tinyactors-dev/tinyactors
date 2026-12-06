// Collections and typed arrays made from iterables on the iteration driver, and %TypedArray%.from
// with a mapping function: the iterator protocol's calls in order, an adder of the subclass's own,
// an entry that is not an object, the iterator closed when the adder throws.
// Returns 0, or the number of the first check that failed.
function* numbers() { yield 1; yield 2; yield 1; }

export function main() {
  const S = Set, M = Map, WS = WeakSet, WM = WeakMap;
  if (new S(numbers()).size !== 2) return 1;
  const map = new M((function* () { yield ["a", 1]; yield ["b", 2]; })());
  if (map.size !== 2 || map.get("b") !== 2) return 2;
  const key = {};
  if (!new WS([key].values()).has(key) || new WM([[key, 5]].values()).get(key) !== 5) return 3;
  // A subclass's adder is called per value, an array's values too.
  const added = [];
  class Ledger extends Set { add(value) { added.push(value); return super.add(value); } }
  const ledger = new Ledger([5, 6]);
  if (added.join() !== "5,6" || ledger.size !== 2 || !(ledger instanceof Ledger)) return 4;
  // The protocol's reads and calls, in order.
  const log = [];
  const iterable = {
    [Symbol.iterator]() {
      log.push("iterator");
      let i = 0;
      return {
        get next() { log.push("get next"); return () => { log.push("next"); return i < 2 ? { value: ++i, done: false } : { done: true }; }; },
        return() { log.push("return"); return {}; },
      };
    },
  };
  new S(iterable);
  if (log.join() !== "iterator,get next,next,next,next") return 5;
  // An adder that throws closes the iterator, and its exception is thrown.
  log.length = 0;
  class Refusing extends Set { add() { throw new RangeError("full"); } }
  let refused;
  try { new Refusing(iterable); } catch (error) { refused = error; }
  if (!(refused instanceof RangeError) || log.join() !== "iterator,get next,next,return") return 6;
  // An entry that is not an object is a TypeError, and closes the iterator.
  log.length = 0;
  let notEntry;
  try { new M(iterable); } catch (error) { notEntry = error; }
  if (!(notEntry instanceof TypeError) || log.join() !== "iterator,get next,next,return") return 7;
  // Typed arrays from iterables, with and without a mapping function.
  if (new Uint8Array(numbers()).join() !== "1,2,1") return 8;
  if (Int16Array.from(numbers(), function (x, i) { return x * 10 + i + this.base; }, { base: 100 }).join() !== "110,121,112") return 9;
  if (Float64Array.from([1, 2], x => x / 2).join() !== "0.5,1" || Uint8Array.from("123").join() !== "1,2,3") return 10;
  if (Uint8Array.from({ length: 2, 0: 7 }, x => x === undefined ? 9 : x).join() !== "7,9") return 11;
  class Pages extends Uint8Array {}
  const pages = Pages.from(numbers());
  if (!(pages instanceof Pages) || pages.join() !== "1,2,1") return 12;
  let notCallable;
  try { Uint8Array.from([1], 5); } catch (error) { notCallable = error; }
  if (!(notCallable instanceof TypeError)) return 13;
  return 0;
}
