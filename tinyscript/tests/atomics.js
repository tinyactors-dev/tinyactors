// Atomics on one agent: the read-modify-write operations on each integer type, over shared and
// unshared memory, the conversions and their order, the errors, isLockFree and pause, and wait,
// waitAsync and notify answered by the host (the CLI keeps the waiters).
// Returns 0, or the number of the first check that failed.
export async function main() {
  if (Object.prototype.toString.call(Atomics) !== "[object Atomics]" || typeof Atomics.add !== "function" ||
      Atomics.add.length !== 3 || Atomics.compareExchange.length !== 4 || Atomics.pause.length !== 0 ||
      Atomics.waitAsync.name !== "waitAsync") return 1;
  const shared = new SharedArrayBuffer(16);
  const words = new Int32Array(shared);
  // Each operation returns the old value; store returns the value it stored.
  if (Atomics.store(words, 0, 5) !== 5 || Atomics.add(words, 0, 3) !== 5 || Atomics.sub(words, 0, 1) !== 8 ||
      Atomics.and(words, 0, 6) !== 7 || Atomics.or(words, 0, 9) !== 6 || Atomics.xor(words, 0, 3) !== 15 ||
      Atomics.exchange(words, 0, 42) !== 12 || Atomics.load(words, 0) !== 42) return 2;
  if (Atomics.compareExchange(words, 0, 41, 1) !== 42 || words[0] !== 42 ||
      Atomics.compareExchange(words, 0, 42, 1) !== 42 || words[0] !== 1) return 3;
  // Wrapping, and the element type's conversion of the operand.
  const bytes = new Uint8Array(shared, 8, 4);
  if (Atomics.add(bytes, 0, 300) !== 0 || bytes[0] !== 44 || Atomics.sub(bytes, 1, 1) !== 0 || bytes[1] !== 255) return 4;
  const signed = new Int8Array(shared, 12, 4);
  if (Atomics.store(signed, 0, 200) !== 200 || signed[0] !== -56 || Atomics.compareExchange(signed, 0, 200, 7) !== -56 ||
      signed[0] !== 7) return 5;
  if (!Object.is(Atomics.store(words, 1, -0), 0) || Atomics.store(words, 1, 3.9) !== 3 || Atomics.store(words, 1, -Infinity) !== -Infinity ||
      words[1] !== 0) return 6;
  // BigInt64Array and BigUint64Array take and give BigInts.
  const wide = new BigInt64Array(new SharedArrayBuffer(16));
  if (Atomics.store(wide, 0, -1n) !== -1n || Atomics.add(wide, 0, 2n) !== -1n || Atomics.load(wide, 0) !== 1n ||
      Atomics.compareExchange(wide, 1, 0n, 2n ** 63n) !== 0n || wide[1] !== -(2n ** 63n)) return 7;
  const unsigned = new BigUint64Array(2);
  if (Atomics.sub(unsigned, 0, 1n) !== 0n || unsigned[0] !== 2n ** 64n - 1n) return 8;
  // Unshared memory works the same way.
  const plain = new Uint16Array(4);
  if (Atomics.add(plain, 3, 65537) !== 0 || plain[3] !== 1 || Atomics.exchange(plain, 3, 9) !== 1) return 9;
  // The index is converted before the value, and the value after it.
  const order = [];
  Atomics.store(words, { valueOf() { order.push("index"); return 2; } }, { valueOf() { order.push("value"); return 6; } });
  if (order.join() !== "index,value" || words[2] !== 6) return 10;
  let thrown = "";
  try { Atomics.add(new Float64Array(2), 0, 1); } catch (error) { thrown += error.name; }
  try { Atomics.load(new Uint8ClampedArray(2), 0); } catch (error) { thrown += error.name; }
  try { Atomics.load(words, 4); } catch (error) { thrown += error.name; }
  try { Atomics.load(words, -1); } catch (error) { thrown += error.name; }
  try { Atomics.store(wide, 0, 1); } catch (error) { thrown += error.name; }
  try { Atomics.load({}, 0); } catch (error) { thrown += error.name; }
  try { Atomics.wait(new Int32Array(4), 0, 0, 0); } catch (error) { thrown += error.name; }
  try { Atomics.wait(new Uint32Array(shared), 0, 0, 0); } catch (error) { thrown += error.name; }
  try { Atomics.waitAsync(new Int32Array(4), 0, 0, 0); } catch (error) { thrown += error.name; }
  try { Atomics.pause(1.5); } catch (error) { thrown += error.name; }
  try { Atomics.pause("1"); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeErrorTypeErrorRangeErrorRangeErrorTypeErrorTypeErrorTypeErrorTypeErrorTypeErrorTypeErrorTypeError") return 11;
  if (!Atomics.isLockFree(4) || !Atomics.isLockFree(8) || !Atomics.isLockFree(1) || Atomics.isLockFree(3) ||
      Atomics.pause() !== undefined || Atomics.pause(-0) !== undefined || Atomics.pause(7) !== undefined) return 12;
  // notify on unshared memory, or for no waiter, wakes nobody; on unshared memory it converts its arguments still.
  if (Atomics.notify(new Int32Array(4), 0, 1) !== 0 || Atomics.notify(words, 0) !== 0 || Atomics.notify(words, 0, 0) !== 0) return 13;
  // wait: the host compares; a timeout passes on its clock.
  Atomics.store(words, 3, 0);
  if (Atomics.wait(words, 3, 1, 0) !== "not-equal" || Atomics.wait(words, 3, 0, 0) !== "timed-out" ||
      Atomics.wait(words, 3, 0, 5) !== "timed-out" || Atomics.wait(wide, 1, 0n, 0) !== "not-equal") return 14;
  // waitAsync answers at once when the element differs or the timeout is 0.
  const differs = Atomics.waitAsync(words, 3, 1);
  const immediate = Atomics.waitAsync(words, 3, 0, 0);
  if (differs.async !== false || differs.value !== "not-equal" || immediate.async !== false || immediate.value !== "timed-out" ||
      Object.keys(differs).join() !== "async,value") return 15;
  // Otherwise a promise, fulfilled by a notify ("ok") or by its timeout ("timed-out").
  const woken = Atomics.waitAsync(words, 3, 0);
  const late = Atomics.waitAsync(words, 3, 0, 10);
  if (woken.async !== true || !(woken.value instanceof Promise) || Atomics.notify(words, 3, 1) !== 1) return 16;
  if (await woken.value !== "ok" || await late.value !== "timed-out") return 17;
  const both = [Atomics.waitAsync(wide, 0, 1n).value, Atomics.waitAsync(wide, 0, 1n).value];
  if (Atomics.notify(wide, 0) !== 2 || (await Promise.all(both)).join() !== "ok,ok") return 18;
  return 0;
}
