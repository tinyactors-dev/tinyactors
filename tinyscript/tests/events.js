// EventTarget and Event (the DOM standard), and the abort event of an AbortSignal. Returns 0, or
// the number of the first check that failed.
function typeError(make) {
  try { make(); } catch (error) { return error instanceof TypeError; }
  return false;
}

// An order emits its lifecycle as events.
class Order extends EventTarget {
  constructor(id) { super(); this.id = id; this.status = "open"; }
  pay(amount) {
    const event = new Event("paid", { cancelable: true });
    event.amount = amount;
    if (!this.dispatchEvent(event)) return false;
    this.status = "paid";
    return true;
  }
}

class PaymentFailed extends Event {
  constructor(reason) { super("payment-failed"); this.reason = reason; }
}

export function main() {
  const log = [];
  const order = new Order(41);
  if (!(order instanceof EventTarget) || Object.getPrototypeOf(Order.prototype) !== EventTarget.prototype) return 1;
  // Listeners run in the order added, with the target as this and the event as their argument.
  function audit(event) { log.push("audit:" + this.id + ":" + event.type + ":" + event.amount); }
  order.addEventListener("paid", (event) => log.push("phase:" + event.eventPhase + ":" + (event.target === order) + ":" + (event.currentTarget === order)));
  order.addEventListener("paid", audit);
  order.addEventListener("paid", audit); // A duplicate is not added.
  order.addEventListener("shipped", audit);
  if (order.pay(120) !== true || order.status !== "paid") return 2;
  if (log.join("|") !== "phase:2:true:true|audit:41:paid:120") return 3;
  // A listener object's handleEvent is called with the object as this.
  log.length = 0;
  const ledger = { entries: 0, handleEvent(event) { this.entries++; log.push("ledger:" + event.type); } };
  order.addEventListener("paid", ledger);
  order.removeEventListener("paid", audit);
  order.pay(5);
  if (log.join("|") !== "phase:2:true:true|ledger:paid" || ledger.entries !== 1) return 4;
  // preventDefault cancels a cancelable event: dispatchEvent returns false.
  const review = new Order(42);
  review.addEventListener("paid", (event) => { if (event.amount > 1000) event.preventDefault(); });
  if (review.pay(5000) !== false || review.status !== "open" || review.pay(10) !== true) return 5;
  // A passive listener cannot cancel; a non-cancelable event ignores preventDefault.
  const passive = new EventTarget();
  passive.addEventListener("refund", (event) => event.preventDefault(), { passive: true });
  const refund = new Event("refund", { cancelable: true });
  if (passive.dispatchEvent(refund) !== true || refund.defaultPrevented) return 6;
  const plain = new Event("refund");
  plain.preventDefault();
  if (plain.defaultPrevented || plain.cancelable || plain.bubbles || plain.composed) return 7;
  // once removes the listener before it runs; a signal removes it when it aborts.
  const cart = new EventTarget();
  let onceCount = 0, signalCount = 0;
  const session = new AbortController();
  cart.addEventListener("checkout", () => onceCount++, { once: true });
  cart.addEventListener("checkout", () => signalCount++, { signal: session.signal });
  cart.dispatchEvent(new Event("checkout"));
  cart.dispatchEvent(new Event("checkout"));
  session.abort();
  cart.dispatchEvent(new Event("checkout"));
  if (onceCount !== 1 || signalCount !== 2) return 8;
  // stopImmediatePropagation stops the listeners after the current one.
  log.length = 0;
  const ticket = new EventTarget();
  ticket.addEventListener("escalate", (event) => { log.push("first"); event.stopImmediatePropagation(); });
  ticket.addEventListener("escalate", () => log.push("second"));
  ticket.dispatchEvent(new Event("escalate"));
  if (log.join("|") !== "first") return 9;
  // A capture listener is a different listener from a non-capture one; removal matches capture.
  log.length = 0;
  const capture = new EventTarget();
  const note = (name) => () => log.push(name);
  const bubble = note("bubble"), captured = note("capture");
  capture.addEventListener("ship", captured, true);
  capture.addEventListener("ship", bubble);
  capture.dispatchEvent(new Event("ship"));
  capture.removeEventListener("ship", captured);
  capture.dispatchEvent(new Event("ship"));
  capture.removeEventListener("ship", captured, { capture: true });
  capture.dispatchEvent(new Event("ship"));
  if (log.join("|") !== "capture|bubble|capture|bubble|bubble") return 10;
  // A listener removed during a dispatch is not called. (One added during a dispatch waits for the
  // next one in the DOM standard; Node.js calls it at once, so it is not checked here.)
  log.length = 0;
  const queue = new EventTarget();
  const late = () => log.push("late");
  const removed = () => log.push("removed");
  queue.addEventListener("job", () => { log.push("early"); queue.removeEventListener("job", removed); });
  queue.addEventListener("job", removed);
  queue.addEventListener("job", late);
  queue.dispatchEvent(new Event("job"));
  queue.dispatchEvent(new Event("job"));
  if (log.join("|") !== "early|late|early|late") return 11;
  // An event's state after a dispatch, and a subclass of Event.
  const failed = new PaymentFailed("card declined");
  let seen = null;
  order.addEventListener("payment-failed", (event) => { event.stopPropagation(); seen = event.reason + ":" + event.cancelBubble; });
  if (order.dispatchEvent(failed) !== true || seen !== "card declined:true") return 12;
  if (failed.eventPhase !== 0 || failed.currentTarget !== null || failed.target !== order || failed.srcElement !== order) return 13;
  if (failed.isTrusted || failed.composedPath().length !== 0 || failed.timeStamp < 0) return 14;
  if (!(failed instanceof Event) || failed.type !== "payment-failed" || Object.prototype.toString.call(failed) !== "[object Event]") return 15;
  // An event cannot be dispatched again while it is dispatched.
  const nested = new EventTarget();
  let state = "";
  nested.addEventListener("sync", (event) => {
    try { nested.dispatchEvent(event); } catch (error) { state = error.name; }
  });
  nested.dispatchEvent(new Event("sync"));
  // The DOM standard throws an InvalidStateError DOMException; Node.js throws an Error of its own.
  if (state !== "InvalidStateError" && state !== "Error") return 16;
  // returnValue, cancelBubble and initEvent.
  const legacy = new Event("draft", { cancelable: true, bubbles: true });
  legacy.returnValue = false;
  if (!legacy.defaultPrevented || legacy.returnValue !== false || !legacy.bubbles) return 18;
  legacy.initEvent("final", false, false);
  if (legacy.type !== "final" || legacy.bubbles || legacy.cancelable || legacy.defaultPrevented) return 19;
  // AbortSignal is an EventTarget: abort dispatches a trusted abort event, and onabort is a handler.
  log.length = 0;
  const payment = new AbortController();
  const signal = payment.signal;
  if (!(signal instanceof EventTarget) || Object.getPrototypeOf(AbortSignal.prototype) !== EventTarget.prototype) return 20;
  signal.addEventListener("abort", (event) => log.push("listener:" + event.isTrusted + ":" + (event.target === signal) + ":" + signal.aborted));
  const handler = (event) => log.push("handler:" + event.type);
  signal.onabort = handler;
  if (signal.onabort !== handler) return 21;
  payment.abort("timeout");
  payment.abort("again");
  if (log.join("|") !== "listener:true:true:true|handler:abort") return 22;
  signal.onabort = null;
  if (signal.onabort !== null) return 23;
  // Constants, constructors and receivers.
  if (Event.AT_TARGET !== 2 || Event.BUBBLING_PHASE !== 3 || Event.NONE !== 0 || Event.CAPTURING_PHASE !== 1) return 24;
  if (!typeError(() => new Event()) || !typeError(() => Event("x")) || !typeError(() => EventTarget())) return 25;
  if (!typeError(() => order.dispatchEvent({ type: "paid" })) || !typeError(() => order.addEventListener("paid", 5))) return 26;
  if (!typeError(() => EventTarget.prototype.addEventListener.call({}, "x", () => {}))) return 27;
  if (Event.length !== 1 || EventTarget.length !== 0 || EventTarget.prototype.addEventListener.length !== 2) return 28;
  if (Object.prototype.toString.call(order) !== "[object EventTarget]" || "when" in order) return 29;
  // A null callback is ignored, a boolean option is capture.
  order.addEventListener("paid", null);
  order.removeEventListener("paid", null);
  return 0;
}
