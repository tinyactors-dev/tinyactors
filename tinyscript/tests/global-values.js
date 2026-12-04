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
  return failed;
}
