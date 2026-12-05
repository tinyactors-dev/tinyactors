const log = [];
function* gen() { yield 1; yield 2; yield 2; }
const s1 = new Set(new Set([1, 2]).values());
const s2 = new Set(gen());
const m1 = new Map(new Map([[1, "a"]]).entries());
function* pairs() { yield ["k", 1]; yield ["j", 2]; }
const m2 = new Map(pairs());
const s3 = new Set([3, 4]);
const s4 = new Set("abca");
const s5 = new Set(null);
const closing = { [Symbol.iterator]() { return { next() { log.push("next"); return { done: false, value: 5 }; }, return() { log.push("return"); return {}; } }; } };
let error = "";
try { new Map(closing); } catch (e) { error = e.name; }
let weak = "";
try { new WeakSet((function* () { yield {}; yield 1; })()); } catch (e) { weak = e.name; }
const key = {};
const wm = new WeakMap((function* () { yield [key, 9]; })());
console.log([...s1].join(), [...s2].join(), [...m1].join(";"), [...m2].join(";"), [...s3].join(), [...s4].join(), s5.size, error, log.join(), weak, wm.get(key));
