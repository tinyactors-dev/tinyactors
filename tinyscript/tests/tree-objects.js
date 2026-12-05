// Object literals, each in a function the tree lowering takes: names, strings and numbers as keys,
// shorthand, spread, __proto__, and the names anonymous functions take from their keys; ||=, &&= and ??=
// of a member, its object evaluated once and its right side only when it assigns; and member targets
// behind a call, f().p = v, f().p++, delete f().p; methods, getters and setters, with super.
function order(id, total) { return {id: id, total, "status": "open", 2: "second"}; }
function priced(o) { return {...o, total: o.total * 2, currency: "EUR"}; }
function named() { const o = {pay: function () {}, refund: () => 0, keep: function cancel() {}}; return o.pay.name + "," + o.refund.name + "," + o.keep.name; }
function inherited() { const base = {kind: "payment"}; const o = {__proto__: base, amount: 5}; return o.kind + o.amount; }
function quoted() { const o = {"__proto__": {plan: "pro"}}; return o.plan; }
function empty() { const o = {}; return typeof o; }
function nested() { return {customer: {name: "Ada", tier: {level: 2}}}.customer.tier.level; }
function sequence() { let log = ""; const o = {a: (log = log + "a"), b: (log = log + "b")}; return log + o.a + o.b; }
function overwrite() { const o = {total: 1, total: 2}; return o.total; }
function fill(o) { o.n ||= 4; o.z &&= 5; o.m ??= 6; o.q ??= 7; return JSON.stringify(o); }
function value(o) { return (o.a ||= "x") + "," + (o.b &&= "y") + "," + (o.c ??= "z"); }
function once() { let n = 0; const o = {p: {}}; (n = n + 1, o).p.k ||= 1; (n = n + 1, o).p.k ||= 2; return n + "," + o.p.k; }
function lazy() { let n = 0; const o = {t: 1}; o.t ||= (n = n + 1); o.u &&= (n = n + 1); return n; }
let store = {n: 1, list: {k: 2}};
function current() { return store; }
function behind() { current().n++; ++current().n; current().m = 5; current().m += 1; current().x ||= 3; current().x ||= 4; delete current().list.k; return store.n + "," + store.m + "," + store.x + "," + ("k" in store.list); }
function counted() { let n = 0; const o = {v: 1}; function f() { n = n + 1; return o; } f().v++; f().v += 2; return n + "," + o.v; }
function make() { const box = {c: 0}; return {box, inner: () => box}; }
function through(o) { o.inner().c = 9; o.inner().c--; return o.box.c; }
function account() {
    const a = {cents: 250, get dollars() { return this.cents / 100; }, set dollars(d) { this.cents = d * 100; }, "plain"() { return 1; }, 42() { return 2; }};
    a.dollars = 4;
    return a.dollars + "," + a.cents + "," + a.plain() + a.dollars;
}
function greeting() { const base = {greet() { return "hi"; }}; const o = {__proto__: base, greet() { return super.greet() + "!"; }}; return o.greet() + "," + o.greet.name; }
function chained() { const c = {items: 0, add(n) { this.items += n; return this; }}; return c.add(2).add(3).items; }

export function main() {
    const o = order(7, 19.5);
    if (o.id !== 7 || o.total !== 19.5 || o.status !== "open") return 1;
    const p = priced(o);
    if (p.total !== 39 || p.id !== 7 || p.currency !== "EUR" || o.total !== 19.5) return 2;
    if (named() !== "pay,refund,cancel") return 3;
    if (inherited() !== "payment5") return 4;
    if (quoted() !== "pro") return 5;
    if (empty() !== "object") return 6;
    if (nested() !== 2) return 7;
    if (sequence() !== "abaab") return 8;
    if (overwrite() !== 2) return 9;
    if (fill({z: 0, q: 1}) !== "{\"z\":0,\"q\":1,\"n\":4,\"m\":6}") return 10;
    if (value({a: 0, b: 1, c: null}) !== "x,y,z" || once() !== "2,1" || lazy() !== 0) return 11;
    if (behind() !== "3,6,3,false" || counted() !== "2,4" || through(make()) !== 8) return 12;
    if (account() !== "4,400,14" || greeting() !== "hi!,greet" || chained() !== 5) return 13;
    return 0;
}
