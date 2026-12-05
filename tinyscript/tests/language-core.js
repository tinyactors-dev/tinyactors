// The language core as real code writes it (p2-control). Prints 0.
let failures = 0;
// Recursive returns: a body whose result is built from its own call.
function tree(n) { const r = {}; if (n > 0) r.k = tree(n - 1); return r; }
if (JSON.stringify(tree(2)) !== '{"k":{"k":{}}}') failures += 1;
function nested(n) { if (n > 0) { const x = nested(n - 1); return [x, n]; } return "z"; }
if (JSON.stringify(nested(2)) !== '[["z",1],2]') failures += 2;
function even(n) { if (n > 0) { const r = {}; r.odd = odd(n - 1); return r; } return 1; }
function odd(n) { const r = {}; r.even = even(n); return r; }
if (JSON.stringify(even(2)) !== '{"odd":{"even":{"odd":{"even":1}}}}') failures += 4;
function count(n) { if (n === 0) return "s"; return count(n - 1) + n; }
if (count(3) !== "s123") failures += 8;
// Member update: postfix and prefix on a property, an element and a private field.
const o = { x: 1, s: "5", b: 1n, inner: { y: 1 } };
const old = o.x++;
if (old !== 1 || o.x !== 2 || ++o.x !== 3) failures += 16;
if (o.s++ !== 5 || o.s !== 6 || --o.b !== 0n || o.b !== 0n) failures += 32;
o.inner.y++; ++o["inner"].y;
if (o.inner.y !== 3 || -o.inner.y-- !== -3 || o.inner.y !== 2) failures += 64;
const a = [5, 6];
let i = 1;
a[i]--;
if (a[1] !== 5 || a[i - 1]++ !== 5 || ++a[0] !== 7 || a[i++]-- !== 5 || i !== 2 || a[1] !== 4) failures += 128;
class Counter { #n = 0; static #all = 0; bump() { this.#n++; Counter.#all++; return ++this.#n + Counter.#all; } }
if (new Counter().bump() !== 3) failures += 256;
let log = "";
const accessed = { get v() { log += "g"; return 1; }, set v(value) { log += "s" + value; } };
if (accessed.v++ !== 1 || log !== "gs2") failures += 512;
try { Object.freeze(o).x++; failures += 1024; } catch (error) { if (!(error instanceof TypeError)) failures += 1024; }
// Assignment as a value: chained, in arguments, logical, in an arrow, tsc namespaces.
let chainA, chainB;
chainA = chainB = 3;
let held;
const map = new Map().set(1, held = 4);
let unset;
const settled = unset ??= 5;
let later;
const fill = () => later ??= "x";
var Space;
(function (Space) { Space.k = 1; })(Space || (Space = {}));
let total = 1;
total += total *= 2;
if (chainA + chainB !== 6 || map.get(1) !== 4 || held !== 4 || settled !== 5 || unset !== 5 ||
    fill() !== "x" || later !== "x" || Space.k !== 1 || total !== 3) failures += 2048;
let kept = 0;
if ((kept || (kept = 7)) !== 7 || (kept && (kept = 0)) !== 0 || (true ? kept = 1 : 2) !== 1) failures += 4096;
const fixed = 1;
try { const never = (fixed = 2); failures += 8192; } catch (error) { if (!(error instanceof TypeError)) failures += 8192; }
// Shadowing as real code writes it: a module function, a loop head, a catch pattern, an enclosing function.
function step(n) { return n + 1; }
function shadows() {
  const fns = [];
  for (const step of [1, 2]) fns.push(() => step);
  let total = step(fns[0]() + fns[1]());
  { const step = 100; total += step; }
  for (let step = 0; step < 2; step++) total += step;
  const inner = () => { const step = (k) => k * 2; return step(3); };
  const key = "a";
  let keys = "";
  for (const key in { b: 1, c: 2 }) keys += key;
  for (const [key, other] of [[1, 2]]) keys += key + other;
  try { throw { key: 9 }; } catch ({ key }) { keys += key; }
  for (const later of [1]) total += later;
  const later = 0;
  return total + inner() + step(0) + later + keys + key;
}
if (shadows() !== "113bc39a") failures += 16384;
// The comma operator in any expression: in parentheses, return, throw, a condition, a for test, a switch.
function commas() {
  let a = 0, b = 0, out = "";
  const x = (a++, b += 2, a + b);
  for (let i = 0, j = 4; i < j, i < 2; i++, j--) out += i;
  const tag = (o) => (o.k = 1, o);
  const pick = () => { return a = 5, b; };
  while (a++, a < 8) out += a;
  if ((a, b) !== 2) out += "!";
  switch (a, "s") { case (b, "s"): out += "s"; }
  try { throw out += "t", "thrown"; } catch (error) { out += error; }
  const method = { k: 7, m() { return this === undefined ? "u" : this.k; } };
  out += (method.m)();
  out += (0, method.m)();
  try { (0, [1].indexOf)(1); out += "!"; } catch (error) { out += error instanceof TypeError ? "T" : "?"; }
  const kept = { x: 1 };
  out += delete (0, kept.x);
  return out + x + tag({}).k + pick() + kept.x;
}
if (commas() !== "01234567stthrown7uTtrue3121") failures += 32768;
// Labelled statements: break and continue to a label, through a switch, out of a block.
function labels() {
  let out = "";
  outer: for (let i = 0; i < 3; i++) {
    for (let j = 0; j < 3; j++) {
      if (j === 1) continue outer;
      if (i === 2) break outer;
      out += i + "" + j;
    }
  }
  top: do { out += "d"; if (out.length > 2) break top; out += "x"; } while (false);
  found: { for (const k of [1, 2, 3]) if (k === 2) { out += "f"; break found; } out += "!"; }
  scan: for (let i = 0; i < 3; i++) switch (i) { case 0: continue; case 1: continue scan; default: break scan; }
  a: b: for (let i = 0; i < 2; i++) { for (;;) { if (i) break a; continue b; } }
  loop: while (true) { out += "w"; break loop; }
  return out;
}
if (labels() !== "0010dfw") failures += 65536;
console.log(failures);
