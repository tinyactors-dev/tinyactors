// Real shared providers and host waiters: the existing embedding fixture's requests, FIFO wake
// counts, block and byte-offset isolation, cloned aliases, growth, and both atomic element widths.
import { wait, waitAsync, notify, answer, count } from "./atomics-requests.js";

export async function main() {
  if (wait() !== 2 || notify() !== 0 || waitAsync() !== 1 || answer() !== -1 || notify() !== 1) return 1;
  // Yield to the host, not merely another already-fulfilled promise job: the fixture keeps its
  // wait promise private, and the host delivers its reply between guest turns.
  await Atomics.waitAsync(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 1).value;
  if (answer() !== 0) return 2;

  const orders = new SharedArrayBuffer(8, { maxByteLength: 32 });
  const alias = structuredClone(orders), words = new Int32Array(orders);
  let clone = new Int32Array(alias);
  const other = new Int32Array(new SharedArrayBuffer(8));
  const seen = [];
  const first = Atomics.waitAsync(words, 0, 0).value.then(value => seen.push(`first:${value}`));
  const second = Atomics.waitAsync(clone, 0, 0).value.then(value => seen.push(`second:${value}`));
  const offset = Atomics.waitAsync(words, 1, 0).value;
  if (Atomics.notify(other, 0) !== 0 || Atomics.notify(clone, 0, 1) !== 1) return 3;
  await first;
  if (seen.join() !== "first:ok" || Atomics.notify(words, 0) !== 1 || Atomics.notify(words, 1) !== 1) return 4;
  await second;
  if (await offset !== "ok" || seen.join() !== "first:ok,second:ok") return 5;
  if (count({ b: alias }, 7) !== 7 || Atomics.load(words, 0) !== 7) return 11;
  orders.grow(24);
  clone = new Int32Array(alias);
  if (alias.byteLength !== 24 || words.length !== 6 || clone.length !== 6 || Atomics.add(clone, 5, 7) !== 0 || words[5] !== 7) return 6;

  const wide = new BigInt64Array(orders, 8, 1);
  Atomics.store(wide, 0, -2n);
  if (Atomics.wait(wide, 0, -1n, 0) !== "not-equal" || Atomics.wait(wide, 0, -2n, 0) !== "timed-out") return 7;
  const woken = Atomics.waitAsync(wide, 0, -2n).value;
  if (Atomics.notify(wide, 0) !== 1 || await woken !== "ok") return 8;
  const late = Atomics.waitAsync(words, 1, 0, 2);
  if (!late.async || await late.value !== "timed-out") return 9;
  const expired = Atomics.waitAsync(words, 1, 0, 1).value;
  Atomics.wait(other, 0, 0, 3);
  if (Atomics.notify(words, 1) !== 0 || await expired !== "timed-out") return 10;
  return 0;
}
