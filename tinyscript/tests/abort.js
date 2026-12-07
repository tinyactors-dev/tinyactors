// AbortController and AbortSignal (the DOM standard). Returns 0, or the number of the first check
// that failed.
function typeError(make) {
  try { make(); } catch (error) { return error instanceof TypeError; }
  return false;
}

export async function main() {
  // A checkout cancels its payment request: the signal starts live and aborts once.
  const checkout = new AbortController();
  const signal = checkout.signal;
  if (!(signal instanceof AbortSignal) || checkout.signal !== signal) return 1;
  if (signal.aborted || signal.reason !== undefined || signal.throwIfAborted() !== undefined) return 2;
  checkout.abort();
  if (!signal.aborted || !(signal.reason instanceof DOMException) || signal.reason.name !== "AbortError") return 3;
  if (signal.reason.code !== 20 || signal.reason.message !== "This operation was aborted") return 4;
  const first = signal.reason;
  checkout.abort("again");
  if (signal.reason !== first) return 5;
  try { signal.throwIfAborted(); return 6; } catch (error) { if (error !== first) return 7; }
  // A reason is kept as it is.
  const order = new AbortController();
  const why = new Error("order 41 cancelled");
  if (order.abort(why) !== undefined || order.signal.reason !== why) return 8;
  // AbortSignal.abort makes a signal that is aborted already.
  const done = AbortSignal.abort("payment declined");
  if (!done.aborted || done.reason !== "payment declined" || AbortSignal.abort().reason.name !== "AbortError") return 9;
  // Nothing is set as a handler; a value that is not an object is taken as null.
  if (signal.onabort !== null) return 10;
  signal.onabort = undefined;
  if (signal.onabort !== null || Object.hasOwn(signal, "onabort")) return 11;
  // Constructors and receivers.
  if (!typeError(() => new AbortSignal()) || !typeError(() => AbortController()) || !typeError(() => AbortSignal())) return 12;
  if (!typeError(() => AbortController.prototype.abort.call({}))) return 13;
  if (!typeError(() => Object.getOwnPropertyDescriptor(AbortSignal.prototype, "aborted").get.call(checkout))) return 14;
  // The prototypes' shape.
  if (Object.prototype.toString.call(checkout) !== "[object AbortController]" || Object.prototype.toString.call(signal) !== "[object AbortSignal]") return 15;
  if (AbortController.length !== 0 || AbortSignal.abort.length !== 0 || AbortSignal.timeout.length !== 1 || AbortSignal.any.length !== 1) return 16;
  if (typeof Object.getOwnPropertyDescriptor(AbortController.prototype, "signal").get !== "function" || checkout.constructor !== AbortController) return 17;
  if (!Object.getOwnPropertyNames(AbortSignal.prototype).includes("throwIfAborted") || !Object.keys(AbortController.prototype).includes("abort")) return 18;
  // A subclass of AbortController keeps its prototype.
  class CheckoutController extends AbortController { cancel() { this.abort("cancelled by the customer"); } }
  const sub = new CheckoutController();
  sub.cancel();
  if (!(sub instanceof AbortController) || sub.signal.reason !== "cancelled by the customer") return 19;
  // AbortSignal.any follows each signal: the first abort wins, and its listeners run after the source's.
  const shutdown = new AbortController(), deadline = new AbortController();
  const request = AbortSignal.any([shutdown.signal, deadline.signal]);
  const nested = AbortSignal.any([request]);
  const seen = [];
  shutdown.signal.addEventListener("abort", () => seen.push("shutdown:" + request.aborted));
  request.addEventListener("abort", (event) => seen.push("request:" + event.target.reason));
  nested.onabort = () => seen.push("nested:" + nested.reason);
  if (request.aborted || request === shutdown.signal) return 20;
  shutdown.abort("restart");
  deadline.abort("late");
  if (seen.join("|") !== "shutdown:true|request:restart|nested:restart" || request.reason !== "restart") return 21;
  if (AbortSignal.any([AbortSignal.abort("declined"), deadline.signal]).reason !== "declined" || AbortSignal.any([]).aborted) return 22;
  if (!typeError(() => AbortSignal.any([checkout])) || !typeError(() => AbortSignal.any(5))) return 23;
  // AbortSignal.timeout aborts on a timer with a TimeoutError DOMException; a payment request's
  // deadline aborts the signal that follows it too, and the abort event fires once.
  const paymentDeadline = AbortSignal.timeout(5);
  const paymentRequest = AbortSignal.any([paymentDeadline]);
  const fired = [];
  paymentDeadline.onabort = (event) => fired.push(`${event.type}:${event.isTrusted}`);
  paymentRequest.addEventListener("abort", () => fired.push("request:" + paymentRequest.reason.name));
  if (paymentDeadline.aborted || !(paymentDeadline instanceof AbortSignal)) return 24;
  for (const milliseconds of [-1, NaN, Infinity, 2 ** 53]) {
    try { AbortSignal.timeout(milliseconds); return 25; } catch { /* out of an unsigned long long's range */ }
  }
  await new Promise((resolve) => setTimeout(resolve, 20));
  const reason = paymentDeadline.reason;
  if (!(reason instanceof DOMException) || reason.name !== "TimeoutError" || reason.code !== 23 || paymentRequest.reason !== reason) return 26;
  if (fired.join("|") !== "abort:true|request:TimeoutError") return 27;
  return 0;
}
