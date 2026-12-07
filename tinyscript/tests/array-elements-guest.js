// Array.prototype's element loops where a step meets guest code, as an order book does: a list of
// order lines behind a Proxy that logs its traps, an array-like order whose lines are getters, and a
// prototype setter that a push reaches. Each method reads, writes and deletes in the specification's
// order. Returns 0, or the number of the first check that failed.
export function main() {
  const log = [];
  const watched = (lines) => new Proxy(lines, {
    get(t, k, r) { log.push("get " + String(k)); return Reflect.get(t, k, r); },
    has(t, k) { log.push("has " + String(k)); return k in t; },
    set(t, k, v, r) { log.push("set " + String(k)); return Reflect.set(t, k, v, r); },
    deleteProperty(t, k) { log.push("del " + String(k)); return delete t[k]; },
  });
  const lines = watched([1, 2, , 4]);
  if (JSON.stringify(Array.prototype.toReversed.call(lines)) !== "[4,null,2,1]") return 1;
  if (log.join() !== "get length,get 3,get 2,get 1,get 0") return 2;
  log.length = 0;
  if (Array.prototype.includes.call(lines, 4) !== true || Array.prototype.indexOf.call(lines, 4) !== 3 ||
      Array.prototype.lastIndexOf.call(lines, 1) !== 0) return 3;
  if (log.join() !== "get length,get 0,get 1,get 2,get 3,get length,has 0,get 0,has 1,get 1,has 2,has 3,get 3,get length,has 3,get 3,has 2,has 1,get 1,has 0,get 0") return 4;
  if (JSON.stringify(Array.prototype.with.call(lines, -1, 9)) !== "[1,2,null,9]") return 5;
  if (JSON.stringify(Array.prototype.toSpliced.call(lines, 1, 2, "x", "y", "z")) !== '[1,"x","y","z",4]') return 6;
  log.length = 0;
  Array.prototype.reverse.call(lines);
  if (log.join() !== "get length,has 0,get 0,has 3,get 3,set 0,set 3,has 1,get 1,has 2,del 1,set 2") return 7;
  if (Object.keys(lines).join() !== "0,2,3") return 8;
  Array.prototype.copyWithin.call(lines, 0, 2);
  Array.prototype.fill.call(lines, 0, 3);
  if (Array.prototype.push.call(lines, 7, 8) !== 6 || Array.prototype.unshift.call(lines, 5) !== 7 ||
      Array.prototype.shift.call(lines) !== 5) return 9;
  if (JSON.stringify(Object.entries(lines)) !== '[["0",2],["1",1],["2",2],["3",0],["4",7],["5",8]]') return 10;

  // An array-like order whose lines are getters: each read runs its getter, in the method's order.
  const reads = [];
  const order = { length: 3, get 0() { reads.push(0); return "a"; }, 1: "b", get 2() { reads.push(2); return "c"; } };
  if (Array.prototype.includes.call(order, "c") !== true) return 11;
  if (JSON.stringify(Array.prototype.toReversed.call(order)) !== '["c","b","a"]') return 12;
  if (reads.join() !== "0,2,2,0") return 13;

  // A plain cart's searches run in the native, which remembers its chain as plain; an index getter
  // added to Array.prototype afterwards is still met through the cart's hole.
  const cart = ["sku-1", , "sku-3"];
  if (cart.indexOf("sku-2") !== -1 || cart.includes("sku-2")) return 15;
  Object.defineProperty(Array.prototype, "1", { get() { return "sku-2"; }, configurable: true });
  const found = cart.indexOf("sku-2");
  delete Array.prototype[1];
  if (found !== 1 || cart.includes("sku-2")) return 16;

  // A push past the array's end reaches a setter on Array.prototype, which keeps the value.
  const kept = [];
  Object.defineProperty(Array.prototype, "5", { set(v) { kept.push(v); }, configurable: true });
  const book = [1];
  const length = book.push(2, 3, 4, 5, 6);
  delete Array.prototype[5];
  if (length !== 6 || book.length !== 6 || 5 in book || kept.join() !== "6") return 14;
  return 0;
}
