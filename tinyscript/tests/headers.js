// Headers (the Fetch standard). Returns 0, or the number of the first check that failed.
function typeError(make) {
  try { make(); } catch (error) { return error instanceof TypeError; }
  return false;
}

export function main() {
  // The headers of an order service's response: names in lower case, values trimmed.
  const headers = new Headers({ "Content-Type": "application/json", "X-Order-ID": "  ord-41\t" });
  if (headers.get("content-type") !== "application/json" || headers.get("X-ORDER-ID") !== "ord-41") return 1;
  if (!headers.has("x-order-id") || headers.has("x-payment-id") || headers.get("x-payment-id") !== null) return 2;
  // append keeps every value, get joins them; set replaces them all with one.
  headers.append("Cache-Control", "no-store");
  headers.append("cache-control", "private");
  if (headers.get("Cache-Control") !== "no-store, private") return 3;
  headers.set("CACHE-CONTROL", "max-age=60");
  if (headers.get("cache-control") !== "max-age=60") return 4;
  headers.delete("Content-Type");
  if (headers.has("content-type") || headers.get("x-order-id") !== "ord-41") return 5;
  // Set-Cookie values stay apart in getSetCookie.
  const login = new Headers([["Set-Cookie", "session=a1"], ["set-cookie", "cart=7"], ["Vary", "Accept"]]);
  const cookies = login.getSetCookie();
  if (!Array.isArray(cookies) || cookies.length !== 2 || cookies[0] !== "session=a1" || cookies[1] !== "cart=7") return 6;
  if (login.get("set-cookie") !== "session=a1, cart=7" || new Headers().getSetCookie().length !== 0) return 7;
  // A copy is its own list.
  const copy = new Headers(login);
  copy.delete("vary");
  if (!login.has("vary") || copy.has("vary") || copy.get("set-cookie") !== "session=a1, cart=7") return 8;
  // Invalid names and values, pairs of the wrong length, primitives, and calls without new are TypeErrors.
  if (!typeError(() => new Headers({ "bad name": "x" })) || !typeError(() => headers.set("", "x"))) return 9;
  if (!typeError(() => headers.append("x-note", "line\nbreak")) || !typeError(() => headers.set("x-amount", "€5"))) return 10;
  if (!typeError(() => new Headers([["x-only-name"]])) || !typeError(() => new Headers(5))) return 11;
  if (!typeError(() => Headers()) || !typeError(() => Headers.prototype.get.call({}, "x"))) return 12;
  if (!typeError(() => headers.append("x-total"))) return 13;
  // The prototype's shape.
  if (Object.prototype.toString.call(headers) !== "[object Headers]" || Headers.length !== 0) return 14;
  if (Headers.prototype.append.length !== 2 || Headers.prototype.get.length !== 1 || Headers.prototype[Symbol.iterator] !== Headers.prototype.entries) return 15;
  if (!Object.keys(Headers.prototype).includes("getSetCookie") || headers.constructor !== Headers || !(headers instanceof Headers)) return 16;
  // A subclass keeps its prototype.
  class PaymentHeaders extends Headers { idempotent() { return this.has("idempotency-key"); } }
  const payment = new PaymentHeaders({ "Idempotency-Key": "pay-9" });
  if (!payment.idempotent() || !(payment instanceof Headers)) return 17;
  // Iteration sorts the names and combines their values, but for Set-Cookie.
  const reply = new Headers([["X-Trace", "t1"], ["Set-Cookie", "a=1"], ["Accept", "json"], ["x-trace", "t2"], ["set-cookie", "b=2"]]);
  if ([...reply].map((pair) => pair.join(": ")).join("; ") !== "accept: json; set-cookie: a=1; set-cookie: b=2; x-trace: t1, t2") return 18;
  if ([...reply.keys()].join() !== "accept,set-cookie,set-cookie,x-trace" || [...reply.values()].join("|") !== "json|a=1|b=2|t1, t2") return 19;
  const walk = reply.entries();
  if (walk.next().value.join() !== "accept,json") return 20;
  reply.delete("accept");
  if (walk.next().value.join() !== "set-cookie,b=2") return 21;
  if (!walk.next().value || !walk.next().done) return 22;
  if (Object.prototype.toString.call(walk) !== "[object Headers Iterator]" || Object.getPrototypeOf(Object.getPrototypeOf(walk)) !== Object.getPrototypeOf(Object.getPrototypeOf([].keys()))) return 23;
  const seen = [];
  for (const [name, value] of new Headers({ "Content-Type": "text/plain", Allow: "GET" })) seen.push(name + "=" + value);
  if (seen.join("&") !== "allow=GET&content-type=text/plain" || new Map(new Headers({ A: "1" })).get("a") !== "1") return 24;
  // forEach visits the sorted pairs as they are at each step, with its second argument as this.
  const visited = [];
  const order = new Headers({ "X-Order-ID": "ord-41", Accept: "json" });
  order.forEach(function (value, name, target) {
    visited.push(this.tag + name + "=" + value + (target === order));
    if (name === "accept") order.append("Zeta", "late");
  }, { tag: "#" });
  if (visited.join("|") !== "#accept=jsontrue|#x-order-id=ord-41true|#zeta=latetrue" || Headers.prototype.forEach.length !== 1) return 25;
  if (!typeError(() => order.forEach(5)) || !typeError(() => Headers.prototype.forEach.call(new URLSearchParams("a=1"), () => {}))) return 26;
  return 0;
}
