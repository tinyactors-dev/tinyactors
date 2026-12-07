// The typed arrays past Uint8Array: each element type's conversions, views of one buffer through
// several types (little-endian), the shared %TypedArray%.prototype, and the methods over elements.
// Returns 0, or the number of the first check that failed.
export function main() {
  const values = [0, 1, -1, 127, 128, 255, 256, 300.7, -129.5, 65536, 2147483648, NaN, Infinity, 0.5, 1.5, 2.5];
  if (new Int8Array(values).join() !== "0,1,-1,127,-128,-1,0,44,127,0,0,0,0,0,1,2") return 1;
  if (new Uint8ClampedArray(values).join() !== "0,1,0,127,128,255,255,255,0,255,255,0,255,0,2,2") return 2;
  if (new Int16Array(values).join() !== "0,1,-1,127,128,255,256,300,-129,0,0,0,0,0,1,2") return 3;
  if (new Uint16Array(values).join() !== "0,1,65535,127,128,255,256,300,65407,0,0,0,0,0,1,2") return 4;
  if (new Int32Array(values).join() !== "0,1,-1,127,128,255,256,300,-129,65536,-2147483648,0,0,0,1,2") return 5;
  if (new Uint32Array(values).join() !== "0,1,4294967295,127,128,255,256,300,4294967167,65536,2147483648,0,0,0,1,2") return 6;
  if (new Float32Array([0.1, -0, 1e40, NaN]).join() !== "0.10000000149011612,0,Infinity,NaN" || !Object.is(new Float32Array([-0])[0], -0)) return 7;
  if (new Float64Array([0.1, -2.5, 1e300]).join() !== "0.1,-2.5,1e+300") return 8;
  // Element sizes, lengths and the shared prototype.
  const kinds = [Int8Array, Uint8Array, Uint8ClampedArray, Int16Array, Uint16Array, Int32Array, Uint32Array, Float32Array, Float64Array];
  const sizes = [1, 1, 1, 2, 2, 4, 4, 4, 8];
  const base = Object.getPrototypeOf(Uint8Array.prototype);
  for (let i = 0; i < kinds.length; ++i) {
    const kind = kinds[i];
    const made = new kind(3);
    if (kind.BYTES_PER_ELEMENT !== sizes[i] || made.BYTES_PER_ELEMENT !== sizes[i] || made.length !== 3 ||
        made.byteLength !== 3 * sizes[i] || made.buffer.byteLength !== 3 * sizes[i] ||
        Object.getPrototypeOf(kind.prototype) !== base || kind.prototype.constructor !== kind || kind.length !== 3 ||
        Object.prototype.toString.call(made) !== "[object " + kind.name + "]" || !ArrayBuffer.isView(made) ||
        !(made instanceof kind) || kind.from !== Uint8Array.from) return 9;
  }
  // One buffer through several types, little-endian.
  const buffer = new ArrayBuffer(8);
  const bytes = new Uint8Array(buffer);
  const words = new Uint16Array(buffer);
  const longs = new Int32Array(buffer, 4, 1);
  words[0] = 0x1234;
  longs[0] = -2;
  if (bytes.join() !== "52,18,0,0,254,255,255,255" || words[2] !== 65534 || longs.byteOffset !== 4 || longs.buffer !== buffer) return 10;
  new Float64Array(buffer)[0] = 1;
  if (bytes.join() !== "0,0,0,0,0,0,240,63") return 11;
  let thrown = "";
  try { new Uint16Array(buffer, 1); } catch (error) { thrown += error.name; }
  try { new Uint32Array(new ArrayBuffer(6)); } catch (error) { thrown += error.name; }
  try { new Float64Array(buffer, 0, 2); } catch (error) { thrown += error.name; }
  try { Int16Array(1); } catch (error) { thrown += error.name; }
  if (thrown !== "RangeErrorRangeErrorRangeErrorTypeError") return 12;
  // Methods over elements.
  const a = Int16Array.of(5, -3, 300, -3, 7);
  if (a.indexOf(-3) !== 1 || a.lastIndexOf(-3) !== 3 || !a.includes(300) || a.at(-1) !== 7 || a.join("|") !== "5|-3|300|-3|7") return 13;
  if (a.toSorted().join() !== "-3,-3,5,7,300" || a.toReversed().join() !== "7,-3,300,-3,5" || a.with(1, 70000).join() !== "5,4464,300,-3,7") return 14;
  if (a.slice(1, 3).join() !== "-3,300" || !(a.slice(1) instanceof Int16Array) || a.subarray(2).byteOffset !== 4 || a.subarray(2)[0] !== 300) return 15;
  a.subarray(3)[1] = 9;
  if (a[4] !== 9 || a.fill(1, 3).join() !== "5,-3,300,1,1" || a.copyWithin(0, 2).join() !== "300,1,1,1,1") return 16;
  const f = new Float64Array([3, NaN, -0, 0, -Infinity, 1]);
  if (f.sort().join() !== "-Infinity,0,0,1,3,NaN" || !Object.is(f[1], -0) || !f.includes(NaN) || f.indexOf(NaN) !== -1) return 17;
  const u = new Uint32Array([10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 4294967295]);
  if (u.sort().join() !== "1,2,3,4,5,6,7,8,9,10,4294967295" || u.reverse()[0] !== 4294967295) return 18;
  // Conversions between types: set, the constructor and from.
  const wide = new Int32Array([70000, -1, 3]);
  const narrow = new Int8Array(4);
  narrow.set(wide, 1);
  if (narrow.join() !== "0,112,-1,3" || new Uint16Array(wide).join() !== "4464,65535,3" || Float32Array.from(narrow).join() !== "0,112,-1,3") return 19;
  // set within one buffer between types reads the old values first.
  const shared = new ArrayBuffer(8);
  const small = new Uint8Array(shared, 0, 4);
  small.set([1, 2, 3, 4]);
  const big = new Uint16Array(shared);
  big.set(small);
  if (big.join() !== "1,2,3,4") return 20;
  // Index writes convert; out of range and negative indices do nothing; keys and entries count elements.
  const c = new Uint8ClampedArray(2);
  c[0] = 1000;
  c[1] = -5;
  c[2] = 1;
  if (c.join() !== "255,0" || c[2] !== undefined || Object.keys(new Float32Array(3)).length !== 3 || [...new Int32Array([4, 5]).entries()].join(";") !== "0,4;1,5") return 21;
  if (JSON.stringify(Object.entries(new Int16Array([-1, 2]))) !== '[["0",-1],["1",2]]' || [...new Float64Array([0.5, 1])].join() !== "0.5,1") return 22;
  // Float16Array: binary16, rounded to nearest, ties to even.
  const h = new Float16Array([1.5, 65504, 65520, 1e-8, 5.960464477539063e-8, 0.1, -0, NaN, 1 + 2 ** -11, 1 + 3 * 2 ** -11]);
  if (h.join() !== "1.5,65504,Infinity,0,5.960464477539063e-8,0.0999755859375,0,NaN,1,1.001953125" || !Object.is(h[6], -0) ||
      Float16Array.BYTES_PER_ELEMENT !== 2 || new Uint16Array(h.buffer)[0] !== 0x3e00 || new Uint16Array(h.buffer)[1] !== 0x7bff) return 23;
  // %TypedArray%: the abstract constructor every typed array inherits from, which is no global.
  const TypedArray = Object.getPrototypeOf(Int8Array);
  let abstract = "";
  try { TypedArray(); } catch (error) { abstract += error.name; }
  try { new TypedArray(); } catch (error) { abstract += error.name; }
  try { TypedArray.from([]); } catch (error) { abstract += error.name; }
  if (typeof TypedArray !== "function" || TypedArray.name !== "TypedArray" || TypedArray.length !== 0 ||
      TypedArray.prototype !== Object.getPrototypeOf(Float64Array.prototype) || TypedArray.prototype.constructor !== TypedArray ||
      Object.getPrototypeOf(Uint8Array) !== TypedArray || Int8Array.from !== TypedArray.from || Object.hasOwn(Int8Array, "of") ||
      TypedArray[Symbol.species] !== TypedArray || Int16Array[Symbol.species] !== Int16Array || abstract !== "TypeErrorTypeErrorTypeError" ||
      typeof globalThis.TypedArray !== "undefined" || Int8Array.of(1, 2).join() !== "1,2") return 24;
  // BigInt64Array and BigUint64Array: elements are BigInts, a write keeps the low 64 bits (ToBigInt64,
  // ToBigUint64), and one buffer reads as signed or unsigned.
  const signed = new BigInt64Array([-1n, 2n ** 63n, 2n ** 64n + 5n]);
  const unsigned = new BigUint64Array(signed.buffer);
  if (typeof signed[0] !== "bigint" || signed[0] !== -1n || signed[1] !== -(2n ** 63n) || signed[2] !== 5n ||
      unsigned[0] !== 2n ** 64n - 1n || unsigned[1] !== 2n ** 63n || BigInt64Array.BYTES_PER_ELEMENT !== 8 ||
      Object.getPrototypeOf(BigUint64Array) !== TypedArray || BigInt64Array.length !== 3) return 25;
  let content = "";
  try { signed[0] = 1; } catch (error) { content += error.name; }
  try { new BigInt64Array(new Int8Array(1)); } catch (error) { content += error.name; }
  try { new Float64Array(signed); } catch (error) { content += error.name; }
  try { signed.set(new Uint8Array(1)); } catch (error) { content += error.name; }
  signed[0] = "12";
  signed.set([3n], 1);
  if (content !== "TypeErrorTypeErrorTypeErrorTypeError" || signed[0] !== 12n || signed[1] !== 3n ||
      [...unsigned].join() !== "12,3,5" || Object.values(signed).join() !== "12,3,5" || BigUint64Array.of(1n, 2n)[1] !== 2n ||
      Object.getOwnPropertyDescriptor(signed, "2").value !== 5n || signed.subarray(2)[0] !== 5n ||
      new BigUint64Array(new BigInt64Array([-2n]))[0] !== 2n ** 64n - 2n) return 26;
  // Every typed array answers a numeric key itself (10.4.5): an index out of range, a fraction and
  // "-0" are no property, never the prototype's, and a write to one is dropped.
  Object.prototype[7] = "inherited";
  Object.prototype["-0"] = "inherited";
  const keyed = new Float64Array(2);
  keyed["-0"] = 1;
  keyed[1.5] = 1;
  const numeric = keyed[7] === undefined && keyed["-0"] === undefined && keyed[1.5] === undefined && !(7 in keyed) &&
      !("-0" in keyed) && signed[7] === undefined && Object.keys(keyed).join() === "0,1";
  delete Object.prototype[7];
  delete Object.prototype["-0"];
  if (!numeric) return 27;
  // The %TypedArray% methods over BigInts: reads give BigInts, searches compare BigInts (a Number is
  // never found), fill and with convert by ToBigInt, and sort orders signed or unsigned 64 bits.
  const ledger = new BigInt64Array([5n, -6n, 2n ** 63n - 1n, -(2n ** 63n), 0n]);
  const totals = new BigUint64Array([3n, 2n ** 64n - 1n, 0n]);
  let mixed = "";
  try { new BigInt64Array(1).fill(1); } catch (error) { mixed += error.name; }
  try { ledger.with(0, 1); } catch (error) { mixed += error.name; }
  if (ledger.at(-4) !== -6n || ledger.join() !== "5,-6,9223372036854775807,-9223372036854775808,0" || `${totals}` !== "3,18446744073709551615,0" ||
      !ledger.includes(-6n) || ledger.includes(-6) || ledger.indexOf(2n ** 63n) !== -1 || ledger.lastIndexOf(0n) !== 4 ||
      totals.indexOf(-1n) !== -1 || ledger.toSorted().join() !== "-9223372036854775808,-6,0,5,9223372036854775807" ||
      totals.toSorted().join() !== "0,3,18446744073709551615" || new BigUint64Array(2).fill(-1n).join() !== "18446744073709551615,18446744073709551615" ||
      ledger.with(1, 7n)[1] !== 7n || ledger[1] !== -6n || mixed !== "TypeErrorTypeError") return 28;
  // A length read many times answers what the chain says once a prototype changes it: a data
  // property on the type's prototype, then a getter on %TypedArray%.prototype, then the original.
  const prices = new Float64Array(6);
  const total = (array) => { let sum = 0; for (let i = 0; i < array.length; i++) sum += array[i] = i * 1.5; return sum; };
  const intrinsic = Object.getPrototypeOf(Float64Array.prototype);
  const getter = Object.getOwnPropertyDescriptor(intrinsic, "length");
  const lengths = [total(prices), total(prices)];
  Object.defineProperty(Float64Array.prototype, "length", { value: 2, configurable: true });
  lengths.push(total(prices));
  delete Float64Array.prototype.length;
  Object.defineProperty(intrinsic, "length", { get() { return 3; }, configurable: true });
  lengths.push(total(prices), new Int8Array(9).length);
  Object.defineProperty(intrinsic, "length", getter);
  lengths.push(total(prices), prices.length);
  if (lengths.join() !== "22.5,22.5,1.5,4.5,3,22.5,6") return 29;
  return 0;
}
