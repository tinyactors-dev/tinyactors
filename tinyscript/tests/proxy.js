// Proxy over ordinary objects and arrays (d-proxy-slice), in the shapes the corpus uses: xstate's
// and @xstate/store's trigger objects (a get trap answering a function per event type), zod's
// lazy transparent proxy (get, set, has and deleteProperty forwarding through Reflect), and
// stately-agent's handle (get and has over the latest object). Returns 0, or the number of the
// first check that failed.
export function main() {
  // A trigger object: every property is a function that sends an event of its name.
  const sent = [];
  const trigger = new Proxy({}, { get: (_, eventType) => (payload) => sent.push({ type: eventType, payload }) });
  trigger.inc(1);
  trigger["reset"]();
  if (sent.length !== 2 || sent[0].type !== "inc" || sent[0].payload !== 1 || sent[1].type !== "reset") return 1;
  // zod's createTransparentProxy: the target is made at the first operation.
  let made = 0;
  function transparent(getter) {
    let target;
    return new Proxy({}, {
      get(_, prop, receiver) { target ??= getter(); return Reflect.get(target, prop, receiver); },
      set(_, prop, value, receiver) { target ??= getter(); target[prop] = value; return true; },
      has(_, prop) { target ??= getter(); return Reflect.has(target, prop); },
      deleteProperty(_, prop) { target ??= getter(); return Reflect.deleteProperty(target, prop); },
    });
  }
  const shape = transparent(() => { made += 1; return { kind: "object", get label() { return this.kind + "!"; } }; });
  if (made !== 0 || shape.kind !== "object" || made !== 1 || !("kind" in shape) || "other" in shape) return 2;
  shape.extra = 5;
  if (shape.extra !== 5 || !(delete shape.extra) || "extra" in shape || shape.label !== "object!") return 3;
  // stately-agent's stable handle: reads go to the latest object.
  const entry = { latest: { status: "active", ref: 1 } };
  const handle = new Proxy({}, { get: (_, key) => entry.latest[key], has: (_, key) => key in entry.latest });
  entry.latest = { status: "done", ref: 2 };
  if (handle.status !== "done" || !("ref" in handle) || "nothing" in handle) return 4;
  // Traps' arguments: the target, the key as a string or symbol, the value and the receiver.
  const seen = [];
  const target = { a: 1 };
  const symbol = Symbol("s");
  const traced = new Proxy(target, {
    get(t, key, receiver) { seen.push(typeof key, t === target, receiver === traced); return t[key]; },
    set(t, key, value, receiver) { seen.push(key, value, receiver === traced); t[key] = value; return true; },
  });
  traced[symbol]; traced[7]; traced.b = 2;
  if (seen.join() !== "symbol,true,true,string,true,true,b,2,true" || target.b !== 2) return 5;
  // No trap: the target's own operation.
  const list = [1, 2, 3];
  const forward = new Proxy(list, {});
  list.push(4); // forward.push(4) would hand the proxy to a native, which refuses.
  if (forward.length !== 4 || forward[3] !== 4 || !(2 in forward) || !Array.isArray(forward) || list.length !== 4) return 6;
  if (forward.map((x) => x * 2).join() !== "2,4,6,8") return 7;
  // Results: set and deleteProperty that answer false throw in strict code; has converts to a boolean.
  let thrown = "";
  try { new Proxy({}, { set: () => false }).x = 1; } catch (error) { thrown += error.name; }
  try { delete new Proxy({ a: 1 }, { deleteProperty: () => 0 }).a; } catch (error) { thrown += error.name; }
  try { Proxy({}, {}); } catch (error) { thrown += error.name; }
  try { new Proxy({}, 1); } catch (error) { thrown += error.name; }
  try { new Proxy({}, { get: 1 }).x; } catch (error) { thrown += error.name; }
  if (thrown !== "TypeErrorTypeErrorTypeErrorTypeErrorTypeError" || ("x" in new Proxy({}, { has: () => "yes" })) !== true) return 8;
  // Identity, typeof, the constructor, instanceof and keys of collections.
  class Shape {}
  const proxied = new Proxy(new Shape(), {});
  const map = new Map([[proxied, "found"]]);
  if (typeof proxied !== "object" || proxied !== proxied || !(proxied instanceof Shape) || map.get(proxied) !== "found" ||
      "prototype" in Proxy || Proxy.length !== 2 || Proxy.name !== "Proxy" || ![proxied].includes(proxied)) return 9;
  // A callable proxy (xstate's enqueue tracker, chord's staging handle): the apply trap, or the target.
  let tracked = 0;
  function enq(x) { tracked += x; return "done " + x; }
  enq.cancel = (key) => "cancel " + key;
  const tracker = new Proxy(enq, {
    apply(target, thisArg, argArray) { tracked += 100; return Reflect.apply(target, thisArg, argArray); },
    get(target, prop, receiver) {
      const value = Reflect.get(target, prop, receiver);
      return typeof value !== "function" ? value : (...args) => value.apply(target, args);
    },
  });
  if (typeof tracker !== "function" || tracker(5) !== "done 5" || tracked !== 105 || tracker.cancel("t") !== "cancel t" || tracker.length !== 1) return 10;
  const sum = new Proxy((a, b) => a + b, {});
  if (sum(2, 3) !== 5 || sum.call(null, 4, 5) !== 9 || sum.apply(null, [6, 7]) !== 13) return 11;
  const inert = new Proxy(() => {}, { get: (_target, property) => property === "then" ? undefined : "named", apply: () => "applied" });
  const holder = { method: new Proxy(function () { return 1; }, { apply: (_target, thisArg) => thisArg }) };
  if (inert() !== "applied" || inert.anything !== "named" || inert.then !== undefined || holder.method() !== holder) return 12;
  // new of a callable proxy: the construct trap, whose result must be an object, or the target.
  class Point { constructor(x) { this.x = x; } }
  const Plain = new Proxy(Point, {});
  const point = new Plain(3);
  const Scaled = new Proxy(Point, { construct: (target, args, newTarget) => ({ x: args[0] * 10, same: newTarget === Scaled }) });
  if (point.x !== 3 || !(point instanceof Point) || new Scaled(2).x !== 20 || !new Scaled(1).same || new (new Proxy(Map, {}))([[1, 2]]).get(1) !== 2) return 13;
  thrown = "";
  try { new (new Proxy(Point, { construct: () => 1 }))(); } catch (error) { thrown += error.name; }
  try { new (new Proxy(() => {}, {}))(); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeErrorTypeError") return 14;
  // Keys through the traps: zod's transparent proxy lists its target's keys; an ownKeys trap that
  // answers its own keys, filtered by getOwnPropertyDescriptor for Object.keys; and the invariants.
  const lazy = new Proxy({}, {
    ownKeys: () => Reflect.ownKeys({ kind: "object", shape: 1 }),
    getOwnPropertyDescriptor: (_, key) => ({ value: key, enumerable: key !== "shape", configurable: true, writable: true }),
  });
  if (Object.keys(lazy).join() !== "kind" || Reflect.ownKeys(lazy).join() !== "kind,shape") return 15;
  const plain = new Proxy({ b: 1, a: 2, [Symbol.iterator]: 3 }, {});
  if (Object.keys(plain).join() !== "b,a" || Reflect.ownKeys(plain).length !== 3) return 16;
  const keysOf = Object.keys;
  if (keysOf(plain).join() !== "b,a") return 17;
  const sealed = Object.preventExtensions({ fixed: 1 });
  thrown = "";
  try { Reflect.ownKeys(new Proxy(sealed, { ownKeys: () => [] })); } catch (error) { thrown += error.name; }
  try { Reflect.ownKeys(new Proxy({}, { ownKeys: () => ["a", "a"] })); } catch (error) { thrown += error.name; }
  try { Reflect.ownKeys(new Proxy({}, { ownKeys: () => [1] })); } catch (error) { thrown += error.name; }
  try { Object.keys(new Proxy(Object.freeze({ id: 1 }), { getOwnPropertyDescriptor: () => undefined })); } catch (error) { thrown += error.name; }
  try { Object.keys(new Proxy({ id: 1 }, { getOwnPropertyDescriptor: () => ({ value: 1, configurable: false }) })); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeError".repeat(5)) return 18;
  // The other key listings and descriptors through the traps.
  const tag = Symbol("tag");
  const listed = new Proxy({ id: 1, [tag]: 2 }, {
    getOwnPropertyDescriptor: (t, key) => key === "id" ? { value: 10, writable: true, enumerable: true, configurable: true } : Reflect.getOwnPropertyDescriptor(t, key),
  });
  const described = Object.getOwnPropertyDescriptors(listed);
  if (Object.getOwnPropertyNames(listed).join() !== "id" || Object.getOwnPropertySymbols(listed)[0] !== tag ||
      Object.getOwnPropertyDescriptor(listed, "id").value !== 10 || Reflect.getOwnPropertyDescriptor(listed, tag).value !== 2 ||
      described.id.value !== 10 || described[tag].value !== 2 || Object.getOwnPropertyDescriptor(listed, "none") !== undefined) return 19;
  // Values and entries read each enumerable key through the get trap.
  const priced = new Proxy({ total: 4, currency: "EUR" }, { get: (t, key) => key === "total" ? t[key] * 100 : t[key] });
  if (Object.values(priced).join() !== "400,EUR" || Object.entries(priced).map((pair) => pair.join("=")).join() !== "total=400,currency=EUR") return 20;
  // Proxy.revocable: a session handle a host revokes when the session ends; every operation after
  // revoke throws, and revoke is idempotent, nameless (its own name is "") and of length 0.
  const { proxy: session, revoke } = Proxy.revocable({ user: "ana" }, {});
  const pairKeys = Object.keys(Proxy.revocable({}, {}));
  const named = Object.getOwnPropertyDescriptor(revoke, "name");
  if (session.user !== "ana" || revoke.name !== "" || !named || named.value !== "" || revoke.length !== 0 || pairKeys.join() !== "proxy,revoke" ||
      "prototype" in revoke || revoke() !== undefined || revoke() !== undefined || typeof session !== "object" || Proxy.revocable.length !== 2) return 21;
  thrown = "";
  try { session.user; } catch (error) { thrown += error.name; }
  try { session.user = "bo"; } catch (error) { thrown += error.name; }
  try { "user" in session; } catch (error) { thrown += error.name; }
  try { delete session.user; } catch (error) { thrown += error.name; }
  try { Array.isArray(session); } catch (error) { thrown += error.name; }
  try { Proxy.revocable(1, {}); } catch (error) { thrown += error.name; }
  try { new revoke(); } catch (error) { thrown += error.name; }
  const callable = Proxy.revocable(function (a) { return a * 2; }, {});
  if (callable.proxy(4) !== 8) return 22;
  callable.revoke();
  try { callable.proxy(4); } catch (error) { thrown += error.name; }
  try { new callable.proxy(); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeError".repeat(9) || typeof callable.proxy !== "function") return 23;
  // Invariants of traps over a frozen target (chord proxies its immutable states), and Reflect.get
  // through a proxy, which runs its get trap.
  const frozen = Object.freeze({ id: 1 });
  const checks = [];
  const attempt = (f) => { try { f(); checks.push("ok"); } catch (error) { checks.push(error.name); } };
  attempt(() => new Proxy(frozen, { get: (t, k) => t[k] }).id);
  attempt(() => new Proxy(frozen, { get: () => 2 }).id);
  attempt(() => "id" in new Proxy(frozen, { has: () => false }));
  attempt(() => { new Proxy(frozen, { set: () => true }).id = 1; });
  attempt(() => { new Proxy(frozen, { set: () => true }).id = 5; });
  attempt(() => { delete new Proxy(frozen, { deleteProperty: () => true }).id; });
  attempt(() => "x" in new Proxy(Object.preventExtensions({ x: 1 }), { has: () => false }));
  const marker = Symbol("node");
  const noted = new Proxy({ [marker]: 7 }, { get: (t, k, r) => k === "x" ? 2 : Reflect.get(t, k, r) });
  if (checks.join() !== "ok,TypeError,TypeError,ok,TypeError,TypeError,TypeError" || Reflect.get(noted, marker) !== 7 ||
      Reflect.get(noted, "x") !== 2) return 24;
  // getPrototypeOf runs its trap, checked against a target that is not extensible; Object.prototype.toString
  // reads @@toStringTag through the get trap (chord's tracker proxies are compared this way).
  class Payment { }
  const shown = [];
  const show = (f) => { try { shown.push(String(f())); } catch (error) { shown.push(error.name); } };
  const watched = new Proxy({}, { getPrototypeOf: () => Payment.prototype, get: (t, k) => k === Symbol.toStringTag ? "Tracked" : t[k] });
  show(() => Object.getPrototypeOf(watched) === Payment.prototype);
  show(() => Reflect.getPrototypeOf(new Proxy(new Payment(), {})) === Payment.prototype);
  show(() => Object.getPrototypeOf(new Proxy({}, { getPrototypeOf: () => 1 })));
  show(() => Object.getPrototypeOf(new Proxy(Object.preventExtensions({}), { getPrototypeOf: () => Payment.prototype })));
  show(() => Object.prototype.toString.call(watched));
  show(() => Object.prototype.toString.call(new Proxy([], {})));
  show(() => Object.prototype.toString.call(new Proxy(new Date(0), {})));
  show(() => Object.prototype.toString.call(new Proxy({ [Symbol.toStringTag]: "Order" }, {})));
  if (shown.join() !== "true,true,TypeError,TypeError,[object Tracked],[object Array],[object Object],[object Order]") return 25;
  // Tests of a value's kind answer false for a proxy and run no trap (chord's state checks JSON.isRawJSON).
  const counted = [];
  const quiet = new Proxy({ rawJSON: "1" }, { get: (t, k) => { counted.push(k); return t[k]; } });
  if ([JSON.isRawJSON(quiet), ArrayBuffer.isView(new Proxy(new Uint8Array(2), {})), Number.isNaN(quiet), Number.isInteger(quiet)].join() !==
      "false,false,false,false" || counted.length !== 0) return 26;
  // for-in, Object.hasOwn, hasOwnProperty and propertyIsEnumerable ask getOwnPropertyDescriptor through the trap.
  const asked = [];
  const ticket = new Proxy({ id: 7, status: "open" }, { getOwnPropertyDescriptor: (t, k) => { asked.push(k); return k === "status" ?
    { value: "open", enumerable: false, configurable: true } : Reflect.getOwnPropertyDescriptor(t, k); } });
  const enumerated = [];
  for (const key in ticket) enumerated.push(key);
  if (enumerated.join() !== "id" || !Object.hasOwn(ticket, "status") || !ticket.hasOwnProperty("id") || ticket.hasOwnProperty("missing") ||
      Object.prototype.propertyIsEnumerable.call(ticket, "status") || asked.join() !== "id,status,status,id,missing,status") return 27;
  // A callable proxy without a get trap converts by its target's Function.prototype.toString: NativeFunction text.
  const handler = new Proxy(function onPayment(order) { return order; }, { apply: (t, c, args) => t(...args) });
  if ("" + handler !== "function () { [native code] }" || String(handler) !== "function () { [native code] }") return 28;
  const revocable = Proxy.revocable(() => 0, {});
  revocable.revoke();
  try { "" + revocable.proxy; return 29; } catch (error) { if (!(error instanceof TypeError)) return 29; }
  // The listings run each trap in the specification's order: ownKeys, then each string key's
  // getOwnPropertyDescriptor, then an enumerable key's get; an array-like ownKeys answer is read by
  // its length; the invariants against a non-extensible or fixed target are TypeErrors.
  const steps = [];
  const order = new Proxy({total: 12, paid: false}, {
    ownKeys(t) { steps.push("keys"); return Reflect.ownKeys(t); },
    getOwnPropertyDescriptor(t, k) { steps.push("d:" + k); return Reflect.getOwnPropertyDescriptor(t, k); },
    get(t, k) { steps.push("g:" + String(k)); return t[k]; },
  });
  if (JSON.stringify(Object.entries(order)) !== '[["total",12],["paid",false]]' || steps.join() !== "keys,d:total,g:total,d:paid,g:paid") return 30;
  const listing = new Proxy({}, { ownKeys() { return {length: 2, 0: "sku", 1: "qty"}; } });
  if (Reflect.ownKeys(listing).join() !== "sku,qty") return 31;
  const closed = new Proxy(Object.preventExtensions({sku: 1}), { ownKeys() { return ["sku", "extra"]; } });
  try { Reflect.ownKeys(closed); return 32; } catch (error) { if (!(error instanceof TypeError)) return 32; }
  const fixed = new Proxy(Object.defineProperty({}, "id", {value: 1}), { getOwnPropertyDescriptor() { return undefined; } });
  try { Object.getOwnPropertyDescriptor(fixed, "id"); return 33; } catch (error) { if (!(error instanceof TypeError)) return 33; }
  const reported = Object.getOwnPropertyDescriptor(new Proxy({}, { getOwnPropertyDescriptor() { return {value: 5, configurable: true}; } }), "qty");
  if (reported.value !== 5 || reported.writable !== false || reported.enumerable !== false || !reported.configurable) return 34;
  // An object key converts (its toString) before the trap runs, and before a revoked proxy's TypeError.
  const keyed = [];
  const field = { toString() { keyed.push("key"); return "total"; } };
  Object.getOwnPropertyDescriptor(new Proxy({total: 1}, { getOwnPropertyDescriptor(t, k) { keyed.push("trap " + k); return Reflect.getOwnPropertyDescriptor(t, k); } }), field);
  const gone = Proxy.revocable({}, {});
  gone.revoke();
  try { Reflect.getOwnPropertyDescriptor(gone.proxy, field); return 35; } catch (error) { if (!(error instanceof TypeError)) return 35; }
  if (keyed.join() !== "key,trap total,key") return 36;
  // An array iterator over a proxy reads its length and each element by the get trap, at every step:
  // in a for-of, a spread and next() calls, for values, keys and entries.
  const reads = [];
  const lines = new Proxy(["a", "b"], { get(t, k, r) { reads.push(typeof k === "symbol" ? "@@iterator" : k); return Reflect.get(t, k, r); } });
  const walked = [];
  for (const line of lines) walked.push(line);
  if (walked.join() !== "a,b" || reads.join() !== "@@iterator,length,0,length,1,length") return 37;
  const cursor = Array.prototype.entries.call(lines);
  const first = cursor.next(), second = cursor.next(), last = cursor.next();
  if (first.value.join() !== "0,a" || second.value[1] !== "b" || !last.done || last.value !== undefined) return 38;
  if ([...Array.prototype.keys.call(lines)].join() !== "0,1") return 39;
  const dropped = Proxy.revocable(["a"], {});
  const pending = dropped.proxy[Symbol.iterator]();
  dropped.revoke();
  try { pending.next(); return 40; } catch (error) { if (!(error instanceof TypeError)) return 40; }
  // With no trap, the target's getter and setter run with the proxy as this.
  const ledger = {balance: 3, get due() { return this === books ? this.balance : -1; }, set due(v) { this.balance = this === books ? v : -1; }};
  const books = new Proxy(ledger, {});
  books.due = 8;
  if (books.due !== 8 || ledger.balance !== 8) return 41;
  // Reflect.set on a proxy answers a boolean: false for a read-only property or a falsish trap, and a
  // TypeError when a trap claims to change a non-writable, non-configurable property.
  Object.defineProperty(ledger, "opened", {value: 2020});
  const writes = [];
  const audited = new Proxy(ledger, {set(t, k, v, r) { writes.push(k + (r === audited)); return k !== "closed"; }});
  if (!Reflect.set(books, "balance", 1) || ledger.balance !== 1 || Reflect.set(books, "opened", 2021)) return 42;
  if (!Reflect.set(audited, "balance", 2) || Reflect.set(audited, "closed", 1) || writes.join() !== "balancetrue,closedtrue") return 43;
  try { Reflect.set(new Proxy(ledger, {set() { return true; }}), "opened", 2022); return 44; } catch (error) { if (!(error instanceof TypeError)) return 44; }
  if (!Reflect.set(books, "due", 5) || ledger.balance !== 5) return 45;
  // sort of a proxy writes back through its set and deleteProperty traps, holes last.
  const queue = [3, 1, , 2], sortLog = [];
  const ordered = new Proxy(queue, {
    set(t, k, v) { sortLog.push("set " + k); return Reflect.set(t, k, v); },
    deleteProperty(t, k) { sortLog.push("delete " + k); return Reflect.deleteProperty(t, k); },
  });
  if (ordered.sort() !== ordered || queue.length !== 4 || 3 in queue || [queue[0], queue[1], queue[2]].join() !== "1,2,3") return 46;
  if (sortLog.join() !== "set 0,set 1,set 2,delete 3") return 47;
  try { new Proxy([2, 1], {set() { return false; }}).sort((a, b) => a - b); return 48; } catch (error) { if (!(error instanceof TypeError)) return 48; }
  if (Reflect.deleteProperty(new Proxy({id: 1}, {deleteProperty() { return 0; }}), "id")) return 49;
  // A proxy whose target is a proxy: each operation without a trap goes to the next target, the
  // outermost proxy staying the receiver; a trap's invariants are checked against the last target.
  const cart = {lines: 2};
  Object.defineProperty(cart, "owner", {get() { return this === checkout ? "checkout" : "other"; }});
  const checkout = new Proxy(new Proxy(cart, {}), {});
  if (!("lines" in checkout) || checkout.owner !== "checkout" || Reflect.has(checkout, "lines") !== true || Reflect.has(checkout, "gone") !== false) return 50;
  checkout.coupon = "SAVE"; Reflect.set(checkout, "currency", "EUR");
  if (cart.coupon !== "SAVE" || cart.currency !== "EUR" || !(delete checkout.coupon) || !Reflect.deleteProperty(checkout, "currency") || "coupon" in cart) return 51;
  if (!Object.prototype.hasOwnProperty.call(checkout, "lines") || Object.keys(checkout).join() !== "lines") return 52;
  const basket = new Proxy(new Proxy([1, 2], {}), {});
  if (!Array.isArray(basket) || Object.prototype.toString.call(basket) !== "[object Array]") return 53;
  const sealedCart = new Proxy(new Proxy(Object.freeze({total: 10}), {}), {get() { return 11; }});
  try { sealedCart.total; return 54; } catch (error) { if (!(error instanceof TypeError)) return 54; }
  // Object's and Reflect's isExtensible, preventExtensions, setPrototypeOf and defineProperty run the
  // traps, Object's answering the proxy; without a trap the target answers.
  const invoice = {number: 7}, audit = [];
  const reviewed = new Proxy(invoice, {
    defineProperty(t, k, d) { audit.push(k + ":" + Object.keys(d).join("/")); return Reflect.defineProperty(t, k, d); },
    setPrototypeOf(t, p) { audit.push("prototype"); return Reflect.setPrototypeOf(t, p); },
    preventExtensions(t) { audit.push("prevent"); return Reflect.preventExtensions(t); },
    isExtensible(t) { audit.push("extensible"); return Reflect.isExtensible(t); },
  });
  if (Object.defineProperty(reviewed, "paid", {value: true, enumerable: true}) !== reviewed || invoice.paid !== true) return 55;
  if (Object.setPrototypeOf(reviewed, null) !== reviewed || Object.getPrototypeOf(invoice) !== null) return 56;
  if (Object.preventExtensions(reviewed) !== reviewed || Object.isExtensible(reviewed) || Reflect.isExtensible(invoice)) return 57;
  if (audit.join() !== "paid:value/enumerable,prototype,prevent,extensible") return 58;
  const declining = new Proxy({}, {defineProperty() { return false; }, preventExtensions() { return true; }});
  if (Reflect.defineProperty(declining, "due", {value: 1})) return 59;
  try { Object.defineProperty(declining, "due", {value: 1}); return 60; } catch (error) { if (!(error instanceof TypeError)) return 60; }
  try { Reflect.preventExtensions(declining); return 61; } catch (error) { if (!(error instanceof TypeError)) return 61; }
  const ledgerCopy = {};
  if (!Reflect.defineProperty(new Proxy(new Proxy(ledgerCopy, {}), {}), "entries", {value: 3}) || ledgerCopy.entries !== 3) return 62;
  // A private element is never forwarded through a proxy to its target: the proxy holds none.
  class Account { #balance = 7; balance() { return this.#balance; } static holds(o) { return #balance in o; } }
  const account = new Account(), viewed = new Proxy(account, {});
  if (account.balance() !== 7 || Account.holds(viewed) || !Account.holds(account)) return 63;
  try { viewed.balance(); return 64; } catch (error) { if (!(error instanceof TypeError)) return 64; }
  // Array.of with a constructor that makes a proxy defines each item and sets the length through its
  // traps; a trap's throw, or a false the operation needs true, ends it.
  const packed = [];
  function Shipment() {
    return new Proxy({}, {
      defineProperty(t, k, d) { packed.push(k + "=" + d.value); return Reflect.defineProperty(t, k, d); },
      set(t, k, v) { packed.push(k + ":" + v); return Reflect.set(t, k, v); },
    });
  }
  const shipment = Array.of.call(Shipment, "box", "crate");
  if (packed.join() !== "0=box,1=crate,length:2" || shipment[1] !== "crate" || shipment.length !== 2) return 65;
  function Closed() { return new Proxy({}, {set() { return false; }}); }
  try { Array.of.call(Closed, "box"); return 66; } catch (error) { if (!(error instanceof TypeError)) return 66; }
  function Failing() { return new Proxy({}, {defineProperty() { throw new RangeError("full"); }}); }
  try { Array.of.call(Failing, "box"); return 67; } catch (error) { if (!(error instanceof RangeError)) return 67; }
  // A typed array's set from a proxy reads its length, then each element, by the get trap, and
  // converts each element when it is stored; a length past the target's room is a RangeError.
  const weighed = [];
  const weights = new Proxy({length: 2, 0: 5, 1: {valueOf() { weighed.push("v"); return 6; }}}, {get(t, k) { weighed.push(String(k)); return t[k]; }});
  const scale = new Uint8Array(3);
  scale.set(weights, 1);
  if (scale.join() !== "0,5,6" || weighed.join() !== "length,0,1,v") return 68;
  try { new Uint8Array(1).set(weights, 1); return 69; } catch (error) { if (!(error instanceof RangeError)) return 69; }
  // A write through a proxy with no set trap is OrdinarySet onto the proxy: its getOwnPropertyDescriptor
  // trap reads the receiver's property, then defineProperty redefines its value, or creates it.
  const journal = [];
  const quote = new Proxy({status: "draft"}, {
    getOwnPropertyDescriptor(t, k) { journal.push("own " + k); return Reflect.getOwnPropertyDescriptor(t, k); },
    defineProperty(t, k, d) { journal.push("define " + k + " " + Object.keys(d).join("/")); return Reflect.defineProperty(t, k, d); },
  });
  quote.status = "sent";
  quote.total = 40;
  if (journal.join() !== "own status,define status value,own total,define total value/writable/enumerable/configurable" ||
      quote.status !== "sent" || quote.total !== 40) return 70;
  // A read-only property of the receiver: Reflect.set answers false, an assignment throws, and nothing is defined.
  Object.defineProperty(quote, "number", {value: "INV-1", writable: false, configurable: true});
  journal.length = 0;
  if (Reflect.set({}, "number", "INV-2", quote) || journal.join() !== "own number") return 71;
  try { quote.number = "INV-2"; return 72; } catch (error) { if (!(error instanceof TypeError) || quote.number !== "INV-1") return 72; }
  // Reflect.set of an object whose chain holds a proxy reaches the proxy target's set trap, with the object as receiver.
  const forwarded = [];
  const register = new Proxy(new Proxy({}, {set(t, k, v, r) { forwarded.push(k + "=" + v + (r === posting)); return k === "amount"; }}), {});
  const posting = Object.create(register);
  if (!Reflect.set(posting, "amount", 12) || Reflect.set(posting, "memo", "x") || forwarded.join() !== "amount=12true,memo=xtrue") return 73;
  // A deleteProperty trap that locks its target and answers true still may not hide the property it kept.
  const archive = new Proxy({order: 1}, {deleteProperty(t) { Object.preventExtensions(t); return true; }});
  try { Reflect.deleteProperty(archive, "order"); return 74; } catch (error) { if (!(error instanceof TypeError)) return 74; }
  if (!Reflect.deleteProperty(archive, "missing")) return 74;
  // A callable proxy, or a proxy of one, as a prototype: reads and has through it reach the function.
  const handlerFn = new Proxy(new Proxy(function (order, total) {}, {}), {});
  const derived = Object.create(handlerFn);
  if (derived.length !== 2 || !("name" in derived) || derived.missing !== undefined) return 75;
  // setPrototypeOf through a proxy whose target is a proxy: the trap, then the target's isExtensible
  // and getPrototypeOf traps check it, in that order; a trap read through a getter runs too.
  const reparented = [], base = {};
  const sealedOrder = new Proxy(Object.preventExtensions(Object.create(base)), {
    isExtensible(t) { reparented.push("isExtensible"); return Reflect.isExtensible(t); },
    getPrototypeOf(t) { reparented.push("getPrototypeOf"); return Reflect.getPrototypeOf(t); },
  });
  const reorder = new Proxy(sealedOrder, {setPrototypeOf() { reparented.push("setPrototypeOf"); return true; }});
  if (!Reflect.setPrototypeOf(reorder, base) || reparented.join() !== "setPrototypeOf,isExtensible,getPrototypeOf") return 76;
  try { Object.setPrototypeOf(reorder, {}); return 76; } catch (error) { if (!(error instanceof TypeError)) return 76; }
  const deferred = new Proxy({}, Object.defineProperty({}, "setPrototypeOf", {get() { reparented.push("read"); return () => false; }}));
  if (Reflect.setPrototypeOf(deferred, null) || reparented[reparented.length - 1] !== "read") return 76;
  // instanceof asks a proxy on the candidate's chain for its prototype by its getPrototypeOf trap.
  function Refund() {}
  const claimed = new Proxy({}, {getPrototypeOf() { return Refund.prototype; }});
  if (!(claimed instanceof Refund) || !(Object.create(claimed) instanceof Refund) ||
      !Function.prototype[Symbol.hasInstance].call(Refund, claimed) || claimed instanceof Array) return 77;
  // A handler that is itself a proxy: each trap is read by its get trap; a missing one forwards to the target.
  const lookups = [];
  const wishlist = new Proxy([], new Proxy({}, {get(t, name) { lookups.push(name); }}));
  if (!Reflect.defineProperty(wishlist, "0", {value: "sku", writable: true, enumerable: true, configurable: true}) ||
      !Reflect.set(wishlist, "length", 1) || Reflect.getOwnPropertyDescriptor(wishlist, "length").value !== 1 ||
      lookups.join() !== "defineProperty,set,getOwnPropertyDescriptor,defineProperty,getOwnPropertyDescriptor") return 78;
  // Reflect.has of an object whose chain holds a proxy asks that proxy's has trap for keys it lacks.
  const catalog = Object.create(new Proxy({}, {has(t, k) { return k === "sku"; }}));
  if (!Reflect.has(catalog, "sku") || Reflect.has(catalog, "price")) return 79;
  // Constructing through a proxy whose get trap answers the prototype: a base class, a native
  // constructor, a collection from an iterable and a dynamic function all take the trap's prototype.
  function Invoice() { this.total = 5; }
  function Draft() {}
  const read = [];
  const billing = new Proxy(Invoice, {get(t, k, r) { read.push(String(k)); return k === "prototype" ? Draft.prototype : Reflect.get(t, k, r); }});
  const issued = new billing();
  if (issued.total !== 5 || Object.getPrototypeOf(issued) !== Draft.prototype || read.join() !== "prototype") return 80;
  if (Object.getPrototypeOf(Reflect.construct(Object, [], billing)) !== Draft.prototype ||
      Object.getPrototypeOf(Reflect.construct(Array, [], billing)) !== Draft.prototype) return 81;
  const shipments = Reflect.construct(Map, [[["sku", 2]]], new Proxy(Map, {get(t, k, r) { return Reflect.get(t, k, r); }}));
  if (shipments.get("sku") !== 2 || !(shipments instanceof Map)) return 82;
  const dynamicRule = Reflect.construct(Function, ["return 3"], billing);
  if (dynamicRule() !== 3 || Object.getPrototypeOf(dynamicRule) !== Draft.prototype) return 83;
  const untyped = new Proxy(function () {}, {get(t, k, r) { return k === "prototype" ? 1 : Reflect.get(t, k, r); }});
  if (Object.getPrototypeOf(Reflect.construct(Function, [], untyped)) !== Function.prototype) return 84;
  // Error.prototype.toString and Object.fromEntries read a proxy by its traps.
  const failure = new Proxy({name: "PaymentError", message: "declined"}, {});
  if (Error.prototype.toString.call(failure) !== "PaymentError: declined") return 85;
  if (Object.fromEntries(new Proxy([["sku", 4]], {})).sku !== 4) return 86;
  return 0;
}
