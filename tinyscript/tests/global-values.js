// Every built-in global is a value: stored, passed, compared and called through the generic
// call path, the same object as globalThis's property. Returns 0 when every check holds.
function construct(constructor, source) { return new constructor(source); }

export function main() {
  let failed = 0;
  const check = (ok) => { if (!ok) failed++; };
  const M = Map, S = Set;
  check(typeof M === "function" && M === globalThis.Map && S === globalThis.Set);
  const map = construct(M, [[1, "a"], [2, "b"]]);
  check(map.get(2) === "b" && map.size === 2);
  check(Object.getPrototypeOf(map) === Map.prototype && map.constructor === Map && Map.prototype.get === map.get);
  check(Map.prototype[Symbol.toStringTag] === "Map" && Map.name === "Map" && Map.length === 0);
  const set = construct(S, "abca");
  check(set.size === 3 && set.has("c") && Object.getPrototypeOf(set) === Set.prototype);
  check(construct(WeakMap, undefined) instanceof WeakMap && construct(WeakSet, null) instanceof WeakSet);
  const ref = construct(WeakRef, map);
  check(ref.deref() === map && Object.getPrototypeOf(ref) === WeakRef.prototype);
  let threw = false;
  try { M(); } catch (error) { threw = error instanceof TypeError; }
  check(threw);
  const groups = Map.groupBy([1, 2, 3, 4, -0], (value) => value % 2 ? "odd" : value === 0 ? 0 : "even");
  check(groups.get("odd").length === 2 && groups.get("even")[1] === 4 && groups.get(0).length === 1);
  check(Map.groupBy.length === 2 && Map.groupBy.name === "groupBy");
  // JSON and Reflect are namespace objects: values of the global, tagged with their names.
  const J = JSON, R = Reflect;
  check(typeof J === "object" && J === globalThis.JSON && R === globalThis.Reflect);
  check(Object.prototype.toString.call(J) === "[object JSON]" && R[Symbol.toStringTag] === "Reflect");
  check(Object.getPrototypeOf(R) === Object.prototype && J.isRawJSON(J.rawJSON("1")) && J.foo === undefined);
  check(R.get({ a: 3 }, "a") === 3 && R.has({ a: 1 }, "a") && R.ownKeys({ x: 1, y: 2 }).length === 2);
  const tag = Object.getOwnPropertyDescriptor(JSON, Symbol.toStringTag);
  check(!tag.writable && !tag.enumerable && tag.configurable);
  const binding = Object.getOwnPropertyDescriptor(globalThis, "Reflect");
  check(binding.writable && !binding.enumerable && binding.configurable);
  check(JSON.stringify([1]) === "[1]" && Reflect.apply(Math.max, null, [1, 5]) === 5);
  // Reflect.apply read as a value forwards as the direct call does, with the same TypeErrors.
  const apply = Reflect.apply, sum = function (a, b) { return this.base + a + b; };
  check(typeof apply === "function" && apply === R.apply && apply.length === 3 && apply.name === "apply");
  check(apply(sum, { base: 1 }, [2, 3]) === Reflect.apply(sum, { base: 1 }, [2, 3]));
  check(apply(Math.max, undefined, { length: 2, 0: 4, 1: 9 }) === 9 && apply.bind(null, sum, { base: 10 })([1, 1]) === 12);
  let errors = 0;
  for (const [target, list] of [[1, []], [sum, undefined], [sum, 3]]) {
    try { apply(target, undefined, list); } catch (error) { if (error instanceof TypeError) errors++; }
    try { Reflect.apply(target, undefined, list); } catch (error) { if (error instanceof TypeError) errors++; }
  }
  check(errors === 6);
  // Iterator is the abstract constructor over %IteratorPrototype%; Date a value refused when used.
  const I = Iterator, D = Date;
  check(typeof I === "function" && I === globalThis.Iterator && D === globalThis.Date);
  check(I.name === "Iterator" && I.length === 0 && D.name === "Date" && D.length === 7);
  const proto = Object.getPrototypeOf(Object.getPrototypeOf([][Symbol.iterator]()));
  check(I.prototype === proto && D.prototype.constructor === D);
  let refused = 0;
  try { I(); } catch (error) { if (error instanceof TypeError) refused++; }
  try { new I(); } catch (error) { if (error instanceof TypeError) refused++; }
  check(refused === 2);
  class Counter extends Iterator { next() { return { done: true, value: undefined }; } }
  const counter = new Counter();
  check(Object.getPrototypeOf(Counter.prototype) === I.prototype && counter instanceof I && counter.next().done);
  return failed;
}
