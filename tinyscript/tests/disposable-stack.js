// DisposableStack as a checkout uses it: a payment hold, a cart lock and an audit entry each released
// when the checkout ends, the last acquired first; move hands them to a longer-lived owner; errors
// while releasing are thrown as one, wrapped in SuppressedError. Returns 0, or the number of the
// first check that failed.
export function main() {
  const released = [];
  const hold = { id: "hold-1", [Symbol.dispose]() { released.push(this.id); } };
  const checkout = new DisposableStack();
  if (checkout.disposed !== false || checkout.use(hold) !== hold || checkout.use(null) !== null || checkout.use(undefined) !== undefined) return 1;
  const lock = checkout.adopt({ cart: "c1" }, (adopted) => released.push("unlock " + adopted.cart));
  if (lock.cart !== "c1" || checkout.defer(() => released.push("audit")) !== undefined) return 2;
  if (checkout.dispose() !== undefined || released.join() !== "audit,unlock c1,hold-1" || !checkout.disposed) return 3;
  checkout.dispose(); // A second dispose calls nothing.
  if (released.length !== 3) return 4;

  // move: the new stack owns the resources, the old one is disposed without calling any.
  const order = new DisposableStack();
  order.defer(() => released.push("order"));
  const owner = order.move();
  if (!order.disposed || owner.disposed || !(owner instanceof DisposableStack) || released.length !== 3) return 5;
  owner[Symbol.dispose]();
  if (released.at(-1) !== "order" || DisposableStack.prototype[Symbol.dispose] !== DisposableStack.prototype.dispose) return 6;

  // Errors: one is thrown as it is; two become SuppressedError(later, earlier).
  const failing = new DisposableStack();
  const first = new Error("refund failed"), second = new TypeError("unlock failed");
  failing.defer(() => { throw first; });
  failing.defer(() => released.push("between"));
  failing.defer(() => { throw second; });
  let caught;
  try { failing.dispose(); } catch (error) { caught = error; }
  if (!(caught instanceof SuppressedError) || caught.error !== first || caught.suppressed !== second ||
      released.at(-1) !== "between") return 7;
  const single = new DisposableStack();
  single.defer(() => { throw first; });
  try { single.dispose(); } catch (error) { caught = error; }
  if (caught !== first) return 8;

  // @@dispose is read once at use, through a getter too, and called with the value as this.
  let reads = 0;
  const session = { get [Symbol.dispose]() { reads++; return function () { released.push(this === session); }; } };
  const scope = new DisposableStack();
  scope.use(session);
  scope.dispose();
  if (reads !== 1 || released.at(-1) !== true) return 9;

  // Refusals.
  let thrown = "";
  const done = new DisposableStack();
  done.dispose();
  try { DisposableStack(); } catch (error) { thrown += error.name + " "; }
  try { done.use(hold); } catch (error) { thrown += error.name + " "; }
  try { done.defer(() => {}); } catch (error) { thrown += error.name + " "; }
  try { done.move(); } catch (error) { thrown += error.name + " "; }
  try { new DisposableStack().use(1); } catch (error) { thrown += error.name + " "; }
  try { new DisposableStack().use({}); } catch (error) { thrown += error.name + " "; }
  try { new DisposableStack().adopt(1, {}); } catch (error) { thrown += error.name + " "; }
  try { DisposableStack.prototype.dispose.call({}); } catch (error) { thrown += error.name + " "; }
  try { Object.getOwnPropertyDescriptor(DisposableStack.prototype, "disposed").get.call(new Map()); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeError ReferenceError ReferenceError ReferenceError TypeError TypeError TypeError TypeError TypeError") return 10;

  // A subclass, whose move still makes a plain DisposableStack.
  class Transaction extends DisposableStack {}
  const transaction = new Transaction();
  if (!(transaction instanceof Transaction) || Object.getPrototypeOf(transaction.move()) !== DisposableStack.prototype) return 11;
  if (Object.prototype.toString.call(owner) !== "[object DisposableStack]" || DisposableStack.length !== 0 ||
      DisposableStack.prototype.adopt.length !== 2 || DisposableStack.prototype.use.length !== 1) return 12;
  return 0;
}
