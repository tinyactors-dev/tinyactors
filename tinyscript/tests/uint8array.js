// Uint8Array over %TypedArray%.prototype: construction, exotic indices, the methods without
// callbacks, subarray's shared bytes and the conversions. Returns 0, or the number of the first
// check that failed.
export function main() {
  const empty = new Uint8Array();
  if (empty.length !== 0 || empty.byteLength !== 0 || empty.byteOffset !== 0 || empty.join() !== "") return 1;
  const zero = new Uint8Array(3);
  if (zero.length !== 3 || zero[0] !== 0 || zero[2] !== 0 || zero[3] !== undefined) return 2;
  const a = new Uint8Array([1, 2, 300, -1, 1.9, "7", NaN, Infinity]);
  if (a.join() !== "1,2,44,255,1,7,0,0" || a.length !== 8) return 3;
  a[0] = 256 + 9;
  a[100] = 5;
  a[-1] = 5;
  if (a[0] !== 9 || a[100] !== undefined || a.length !== 8 || Object.keys(a).length !== 8) return 4;
  if (Object.getPrototypeOf(Object.getPrototypeOf(a)) === Object.prototype ||
      Object.getPrototypeOf(a) !== Uint8Array.prototype || !(a instanceof Uint8Array) ||
      Uint8Array.BYTES_PER_ELEMENT !== 1 || a.BYTES_PER_ELEMENT !== 1 || Uint8Array.length !== 3 ||
      Object.prototype.toString.call(a) !== "[object Uint8Array]") return 5;
  if (String(a) !== "9,2,44,255,1,7,0,0" || `${new Uint8Array([1, 2])}` !== "1,2" || a.toString() !== String(a)) return 6;
  const b = Uint8Array.of(5, 1, 4, 1, 3);
  if (b.at(-1) !== 3 || b.at(9) !== undefined || b.indexOf(1) !== 1 || b.lastIndexOf(1) !== 3 ||
      !b.includes(4) || b.includes("4") || b.indexOf(1, 2) !== 3 || b.lastIndexOf(1, 2) !== 1) return 7;
  if (b.slice(1, 3).join() !== "1,4" || b.toSorted().join() !== "1,1,3,4,5" || b.join("-") !== "5-1-4-1-3" ||
      b.toReversed().join() !== "3,1,4,1,5" || b.with(0, 9).join() !== "9,1,4,1,3" || b[0] !== 5) return 8;
  const c = Uint8Array.from([0, 1, 2, 3, 4, 5]);
  const view = c.subarray(2, 5);
  view[0] = 99;
  if (c[2] !== 99 || view.byteOffset !== 2 || view.length !== 3 || view.subarray(1).byteOffset !== 3) return 9;
  c.copyWithin(0, 3);
  if (c.join() !== "3,4,5,3,4,5") return 10;
  c.set([7, 8], 4);
  c.set(new Uint8Array([1]), 0);
  if (c.join() !== "1,4,5,3,7,8") return 11;
  c.fill(6, 1, 3).reverse();
  if (c.join() !== "8,7,3,6,6,1" || c.sort().join() !== "1,3,6,6,7,8") return 12;
  let sum = 0;
  for (const byte of c) sum += byte;
  if (sum !== 31 || [...c.keys()].join() !== "0,1,2,3,4,5" || [...c.entries()][1].join() !== "1,3") return 13;
  const copy = new Uint8Array(c);
  copy[0] = 200;
  if (c[0] !== 1 || new Uint8Array({length: 2, 0: 4, 1: 5}).join() !== "4,5") return 14;
  try { c.set([1, 2], 5); return 15; } catch (error) { if (!(error instanceof RangeError)) return 15; }
  try { Uint8Array(1); return 16; } catch (error) { if (!(error instanceof TypeError)) return 16; }
  try { new Uint8Array(-1); return 17; } catch (error) { if (!(error instanceof RangeError)) return 17; }
  // get %TypedArray%.prototype[@@toStringTag]: the name of a typed array, undefined for anything else (23.2.3.38).
  const tag = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(Uint8Array.prototype), Symbol.toStringTag);
  if (c[Symbol.toStringTag] !== "Uint8Array" || c.subarray(1)[Symbol.toStringTag] !== "Uint8Array") return 18;
  if (typeof tag.get !== "function" || tag.set !== undefined || tag.enumerable || !tag.configurable) return 19;
  if (tag.get.name !== "get [Symbol.toStringTag]" || tag.get.length !== 0) return 20;
  if (tag.get.call(3) !== undefined || tag.get.call({}) !== undefined || tag.get.call([]) !== undefined) return 21;
  return 0;
}
