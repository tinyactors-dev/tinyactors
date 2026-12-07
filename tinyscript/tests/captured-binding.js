/* Reads of a captured const or never-assigned let in its own function after its initialization
 * take a plain local beside the cell; before it they still meet its dead zone. */
function loopTdz() {
  const out = [];
  let k = 0;
  for (let i = 0; i < 2; i++) {
    try { if (k) out.push(c); } catch (e) { out.push(e.name); }
    const c = i * 10;
    out.push(() => c);
    out.push(c + 1);
    k = 1;
  }
  return out.map((v) => typeof v === "function" ? v() : v).join(",");
}
function hoisted() {
  const r = [];
  r.push(read());
  const value = "v";
  function read() { try { return value; } catch (e) { return e.name; } }
  r.push(read(), value);
  return r.join(",");
}
function unassignedLet() {
  let n = 4;
  const f = () => n * 2;
  let s = 0;
  for (let i = 0; i < 3; i++) s += n;
  return s + f();
}
function perIteration() {
  const fs = [];
  for (const x of [1, 2, 3]) { const y = x * 2; fs.push(() => x + y); if (y > 100) break; }
  return fs.map((f) => f()).join(",");
}
export function main() {
  const expected = "0,1,ReferenceError,10,11 | ReferenceError,v,v | 20 | 3,6,9";
  const got = [loopTdz(), hoisted(), unassignedLet(), perIteration()].join(" | ");
  return got === expected ? 0 : got;
}
