export function main() {
  const define = Object.defineProperty;
  const many = Object.defineProperties;
  const key = Symbol("last");
  const target = {};
  const bag = {};
  const first = {value: 1};
  const trace = [];
  define(bag, "first", {enumerable: true, get: function() {
    trace.push(1);
    define(bag, "second", {enumerable: true});
    bag.extra = {value: 12};
    delete bag.absent;
    return first;
  }});
  define(bag, "second", {configurable: true, get: function() {
    console.log("reading bag");
    trace.push(2);
    first.value = 9;
    if (Object.hasOwn(target, "first")) throw 99;
    return {get: function() { return this.first + 1; }};
  }});
  bag.absent = {value: 3};
  define(bag, key, {enumerable: true, get: function() {
    trace.push(3);
    return {value: 4, writable: true};
  }});
  if (many(target, bag) !== target || trace.length !== 3 || trace[0] !== 1 || trace[1] !== 2 || trace[2] !== 3) return 1;
  if (target.first !== 1 || target.second !== 2 || target[key] !== 4 || Object.hasOwn(target, "extra") || Object.hasOwn(target, "absent")) return 2;
  const partial = {};
  try { many(partial, {ok: {value: 42}, invalid: 0}); return 3; } catch(e) { if (e.name !== "TypeError") return 4; }
  if (Object.hasOwn(partial, "ok")) return 5;
  define(partial, "locked", {value: 1});
  try { many(partial, {ok: {value: 42}, locked: {value: 2}}); return 6; } catch(e) { if (e.name !== "TypeError") return 7; }
  if (partial.ok !== 42 || partial.locked !== 1) return 8;
  const proto = {inherited: 7};
  const derived = Object.create(proto, {own: {value: 12}});
  if (Object.getPrototypeOf(derived) !== proto || derived.inherited !== 7 || derived.own !== 12 || Object.keys(derived).length !== 0) return 9;
  const create = Object.create;
  if (create(null, {n: {value: 23}}).n !== 23 || Object.getPrototypeOf(create(null, undefined)) !== null) return 10;
  if (many(target, false) !== target) return 11;
  try { many(target, null); return 12; } catch(e) { if (e.name !== "TypeError") return 13; }
  try { many(target, "abc"); return 14; } catch(e) { if (e.name !== "TypeError") return 15; }
  const opts = {};
  define(opts, "a", {enumerable: true, get: () => { throw 19; }});
  try { many(1, opts); return 16; } catch(e) { if (e.name !== "TypeError") return 17; }
  const a = [];
  if (many(a, {2: {value: 24}}) !== a || a.length !== 3 || a[2] !== 24) return 18;
  return 0;
}
