// %TypedArray%.prototype's callback methods, which run on the visit driver: the arguments each
// callback gets, the results, a species constructor for map and filter, a buffer detached by the
// callback, BigInt elements, and a callback that throws.
// Returns 0, or the number of the first check that failed.
export function main() {
  const numbers = new Float64Array([3, 1.5, -2, 8]);
  const seen = [];
  const receiver = {};
  numbers.forEach(function (value, index, array) { seen.push(value, index, array === numbers, this === receiver); }, receiver);
  if (seen.join() !== "3,0,true,true,1.5,1,true,true,-2,2,true,true,8,3,true,true") return 1;
  if (!numbers.every(x => x > -5) || numbers.every(x => x > 0) || !numbers.some(x => x < 0) || numbers.some(x => x > 8)) return 2;
  if (numbers.find(x => x < 2) !== 1.5 || numbers.findIndex(x => x < 0) !== 2 || numbers.findLast(x => x > 2) !== 8 ||
      numbers.findLastIndex(x => x > 100) !== -1 || numbers.find(x => x > 100) !== undefined) return 3;
  if (numbers.reduce((sum, x) => sum + x) !== 10.5 || numbers.reduceRight((text, x) => text + x, "") !== "8-21.53") return 4;
  let empty;
  try { new Int8Array(0).reduce((a, b) => a + b); } catch (error) { empty = error; }
  if (!(empty instanceof TypeError) || new Int8Array(0).reduce((a, b) => a + b, 7) !== 7) return 5;
  // map makes an array of the receiver's type and converts each result to it.
  const doubled = new Uint8Array([100, 200, 3]).map(x => x * 2);
  if (!(doubled instanceof Uint8Array) || doubled.join() !== "200,144,6") return 6;
  const kept = new Int16Array([5, -1, 7, -3]).filter(x => x > 0);
  if (!(kept instanceof Int16Array) || kept.join() !== "5,7") return 7;
  // A species constructor makes map's result first and filter's last, with the count it needs.
  const made = [];
  class Counted extends Int32Array {
    constructor(length) { made.push(length); super(length); }
  }
  const counted = new Counted(4);
  counted.set([1, 2, 3, 4]);
  made.length = 0;
  const mapped = counted.map((x, i) => { made.push("call" + i); return x * 10; });
  if (!(mapped instanceof Counted) || mapped.join() !== "10,20,30,40" || made.join() !== "4,call0,call1,call2,call3") return 8;
  made.length = 0;
  const filtered = counted.filter(x => { made.push("call"); return x % 2 === 0; });
  if (!(filtered instanceof Counted) || filtered.join() !== "2,4" || made.join() !== "call,call,call,call,2") return 9;
  // A species whose result is too short is a TypeError.
  const short = new Uint8Array(3);
  short.constructor = { [Symbol.species]: function () { return new Uint8Array(1); } };
  let tooShort;
  try { short.map(x => x); } catch (error) { tooShort = error; }
  if (!(tooShort instanceof TypeError)) return 10;
  // A callback that detaches the buffer: later elements read as undefined.
  const buffer = new ArrayBuffer(4);
  const view = new Uint8Array(buffer);
  view.set([1, 2, 3, 4]);
  const values = [];
  view.forEach(value => { values.push(value); if (values.length === 2) buffer.transfer(); });
  if (values.join() !== "1,2,," || values[2] !== undefined) return 11;
  let detached;
  try { view.forEach(() => {}); } catch (error) { detached = error; }
  if (!(detached instanceof TypeError)) return 12;
  // BigInt elements.
  const big = new BigInt64Array([1n, -2n, 3n]);
  if (big.reduce((a, b) => a + b) !== 2n || big.map(x => x * 2n).join() !== "2,-4,6" || big.findIndex(x => x === -2n) !== 1) return 13;
  // A callback that is not callable, a receiver that is not a typed array, and a callback that throws.
  let notCallable, notTyped, thrown;
  try { numbers.map(5); } catch (error) { notCallable = error; }
  try { Uint8Array.prototype.every.call([1], () => true); } catch (error) { notTyped = error; }
  try { numbers.some(x => { if (x < 0) throw new RangeError("stop"); return false; }); } catch (error) { thrown = error; }
  if (!(notCallable instanceof TypeError) || !(notTyped instanceof TypeError) || !(thrown instanceof RangeError)) return 14;
  // A long loop of a simple callback, the transactional fast path's case.
  const long = new Float32Array(1000).map((x, i) => i);
  if (long.reduce((a, b) => a + b, 0) !== 499500 || long.filter(x => x % 2).length !== 500) return 15;
  return 0;
}
