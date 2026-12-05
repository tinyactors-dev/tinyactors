// Lowered built-ins read their owner's live property once it is patched (d-patched-builtins):
// Date.now, JSON.parse, JSON.stringify and Reflect.apply, called and read as values, after an
// assignment, Object.defineProperty and a getter, as vitest's spyOn patches them. Returns 0, or
// the number of the first check that failed.
function patch(owner, key, value) { owner[key] = value; }

export function main() {
  // Unpatched, each is its native and its lowering.
  const parse = JSON.parse, stringify = JSON.stringify, now = Date.now, apply = Reflect.apply;
  if (typeof Date.now() !== "number" || JSON.parse("[1]")[0] !== 1 || JSON.stringify({a: 1}) !== '{"a":1}') return 1;
  if (Reflect.apply(Math.max, null, [1, 5]) !== 5 || JSON.parse('{"a":1}', (k, v) => typeof v === "number" ? v + 1 : v).a !== 2) return 2;

  // An assignment: the call and the value read both see it, with the owner as receiver and every argument.
  const seen = [];
  function spy(a, b, c) { seen.push(this === JSON, a, b, c); return "spied"; }
  patch(JSON, "stringify", spy);
  if (JSON.stringify !== spy || JSON.stringify({a: 1}, null, 2) !== "spied") return 3;
  if (seen[0] !== true || seen[1].a !== 1 || seen[2] !== null || seen[3] !== 2) return 4;
  patch(JSON, "stringify", stringify);
  if (JSON.stringify !== stringify || JSON.stringify([2]) !== "[2]") return 5;

  // Object.defineProperty, as a clock a test controls.
  Object.defineProperty(Date, "now", {value: () => 1234, writable: true, configurable: true});
  if (Date.now() !== 1234 || Date.now() + 1 !== 1235) return 6;
  const read = Date.now;
  if (read() !== 1234) return 7;
  Object.defineProperty(Date, "now", {value: now, writable: true, configurable: true});
  if (Date.now !== now || typeof Date.now() !== "number" || Date.now() === 1234) return 8;

  // A getter: a value read calls it. (A call through an accessor stops with UNSUPPORTED.)
  let reads = 0;
  Object.defineProperty(JSON, "parse", {get() { reads++; return (text) => "got " + text; }, configurable: true});
  const live = JSON.parse;
  if (reads !== 1 || live("x") !== "got x") return 9;
  Object.defineProperty(JSON, "parse", {value: parse, writable: true, configurable: true});
  if (JSON.parse("3") !== 3 || JSON.parse !== parse) return 10;

  // A spy that calls the original, as vitest's does, with a reviver; a replacement that answers null.
  let calls = 0;
  patch(JSON, "parse", (text, reviver) => { calls++; return parse(text, reviver); });
  if (JSON.parse("[1]", (k, v) => typeof v === "number" ? v * 10 : v)[0] !== 10 || JSON.parse("4") !== 4 || calls !== 2) return 13;
  patch(JSON, "parse", parse);
  patch(JSON, "stringify", () => null);
  if (JSON.stringify({a: 1}) !== null) return 14;
patch(JSON, "stringify", stringify);

// The arguments as written: a spy counts them, an explicit undefined included.
const counts = [];
function count() { counts.push(arguments.length); return "n"; }
patch(JSON, "stringify", count);
patch(JSON, "parse", count);
JSON.stringify(1); JSON.stringify(1, undefined); JSON.stringify(1, null, undefined); JSON.stringify(1, [], 2);
JSON.parse("1"); JSON.parse("1", undefined); JSON.parse("1", (k, v) => v);
patch(JSON, "stringify", stringify);
patch(JSON, "parse", parse);
if (counts.join() !== "1,2,3,3,1,2,2") return 15;

// Reflect.apply.
  patch(Reflect, "apply", (f, receiver, list) => list.length);
  if (Reflect.apply(Math.max, null, [1, 5, 9]) !== 3) return 11;
  patch(Reflect, "apply", apply);
  if (Reflect.apply(Math.max, null, [1, 5]) !== 5) return 12;
  return 0;
}
