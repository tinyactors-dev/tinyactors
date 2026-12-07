// AsyncDisposableStack as a checkout's async cleanup uses it: a payment hold released through an
// async @@asyncDispose, a cart lock through a sync @@dispose, an audit flush deferred; each result
// awaited, the last pushed first. Errors reject disposeAsync's promise, two as a SuppressedError.
// Returns 0, or the number of the first check that failed.
export async function main() {
  const released = [];
  const hold = { async [Symbol.asyncDispose]() { await null; released.push("hold"); } };
  const lock = { [Symbol.dispose]() { released.push("lock"); return "ignored"; } };
  const checkout = new AsyncDisposableStack();
  if (checkout.use(hold) !== hold || checkout.use(lock) !== lock || checkout.use(null) !== null) return 1;
  checkout.adopt("order-7", async (id) => { released.push("adopt " + id); });
  checkout.defer(() => { released.push("audit"); });
  const done = checkout.disposeAsync();
  if (!(done instanceof Promise) || !checkout.disposed || released.join() !== "audit") return 2;
  if (await done !== undefined || released.join() !== "audit,adopt order-7,lock,hold") return 3;
  if (await checkout.disposeAsync() !== undefined || released.length !== 4) return 4;

  // move, and @@asyncDispose is disposeAsync.
  const order = new AsyncDisposableStack();
  order.defer(() => released.push("order"));
  const owner = order.move();
  if (!order.disposed || owner.disposed || released.length !== 4) return 5;
  await owner[Symbol.asyncDispose]();
  if (released.at(-1) !== "order" || AsyncDisposableStack.prototype[Symbol.asyncDispose] !== AsyncDisposableStack.prototype.disposeAsync) return 6;

  // Errors: a throw, a rejection and a sync @@dispose's throw, kept the last first.
  const first = new Error("refund failed"), second = new TypeError("unlock failed"), third = new RangeError("flush failed");
  const failing = new AsyncDisposableStack();
  failing.use({ [Symbol.dispose]() { throw first; } });
  failing.defer(async () => { throw second; });
  failing.defer(() => { throw third; });
  let caught;
  try { await failing.disposeAsync(); } catch (error) { caught = error; }
  if (!(caught instanceof SuppressedError) || caught.error !== first || !(caught.suppressed instanceof SuppressedError) ||
      caught.suppressed.error !== second || caught.suppressed.suppressed !== third) return 7;

  // A wrong receiver rejects; refusals of the other methods throw.
  let rejected = "";
  await AsyncDisposableStack.prototype.disposeAsync.call({}).catch((error) => { rejected = error.name; });
  if (rejected !== "TypeError") return 8;
  let thrown = "";
  const empty = new AsyncDisposableStack();
  await empty.disposeAsync();
  try { AsyncDisposableStack(); } catch (error) { thrown += error.name + " "; }
  try { empty.use(hold); } catch (error) { thrown += error.name + " "; }
  try { new AsyncDisposableStack().use({}); } catch (error) { thrown += error.name + " "; }
  try { new AsyncDisposableStack().use(1); } catch (error) { thrown += error.name + " "; }
  try { new AsyncDisposableStack().defer(1); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeError ReferenceError TypeError TypeError TypeError") return 9;
  if (Object.prototype.toString.call(owner) !== "[object AsyncDisposableStack]" || AsyncDisposableStack.length !== 0 ||
      AsyncDisposableStack.prototype.adopt.length !== 2) return 10;
  return 0;
}
