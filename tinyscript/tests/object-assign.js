export function main() {
  const define = Object.defineProperty;
  const assign = Object.assign;
  const symbol = Symbol("last");
  const source = {};
  const next = {};
  const target = {};
  const sequence = [];
  define(source, "first", {enumerable: true, get: function() {
    sequence.push(1);
    define(source, "second", {enumerable: true});
    source.createdTooLate = 1;
    delete source.removed;
    return "one";
  }});
  define(source, "second", {configurable: true, get: function() {
    sequence.push(3);
    return 2;
  }});
  source.removed = 3;
  source[symbol] = 4;
  const parent = {};
  define(parent, "first", {set: function(v) {
    console.log("writing first");
    sequence.push(2);
    this.v = v;
    next.fromSetter = 32;
  }});
  Object.setPrototypeOf(target, parent);
  const copied = assign(target, null, source, undefined, next);
  if (copied !== target || target.v !== "one" || target.second !== 2 || target[symbol] !== 4 || target.fromSetter !== 32) return 1;
  if (Object.hasOwn(target,"first") || Object.hasOwn(target,"createdTooLate") || Object.hasOwn(target,"removed")) return 2;
  if (sequence.length !== 3 || sequence[0] !== 1 || sequence[1] !== 2 || sequence[2] !== 3) return 3;
  const readonly = {};
  define(readonly, "x", {value: 1});
  try { assign(readonly, {before: 2, x: 3, after: 4}); return 4; } catch(e) { if(e.name !== "TypeError") return 5; }
  if (readonly.before !== 2 || readonly.x !== 1 || Object.hasOwn(readonly,"after")) return 6;
  const marker = {};
  const throwing = {};
  define(throwing, "x", {enumerable:true, get: () => { throw marker; }});
  try { assign({}, throwing); return 7; } catch(e) { if(e !== marker) return 8; }
  define(target, "broken", {set: () => {throw marker;}});
  try { assign(target, {broken: 3, ignored: 9}); return 9; } catch(e) { if(e !== marker) return 10; }
  if (Object.hasOwn(target,"ignored")) return 11;
  const chars = assign({}, "xy");
  if (chars[0] !== "x" || chars[1] !== "y" || Object.hasOwn(chars, "length")) return 12;
  const boxed = assign(2, {message: "ok"});
  if (boxed.valueOf() !== 2 || boxed.message !== "ok") return 13;
  try { assign(null, throwing); return 14; } catch(e) { if(e.name !== "TypeError") return 15; }
  const p = {};
  const replacement = {newField: 42};
  const bag = Object.create(null);
  bag.__proto__ = replacement;
  assign(p, bag);
  if (Object.getPrototypeOf(p) !== replacement || Object.hasOwn(p, "__proto__")) return 16;
  if (assign(target) !== target) return 17;
  return 0;
}
