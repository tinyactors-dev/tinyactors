// Matches backend_fixture() in tests/embedding/compiler.c: main must return 55 in a real engine.
function total(n: number): number {
  let s = 0;
  for (let i = 1; i <= n; i++) s += i;
  return s;
}
export function main(): number { return total(10); }
export function boom(): number {
  const x: unknown = null;
  return (x as { a: number }).a;
}
export function guarded(n: number): number {
  let s = 0;
  try { s += total(n) * total(n + 1) - total(s); } catch { s = -1; }
  try { s += total(n) * total(n + 2) - total(s); } catch { s = -2; }
  try { s += total(n) * total(n + 3) - total(s); } catch { s = -3; }
  try { s += total(n) * total(n + 4) - total(s); } catch { s = -4; }
  try { s += total(n) * total(n + 5) - total(s); } catch { s = -5; }
  try { s += total(n) * total(n + 6) - total(s); } catch { s = -6; }
  try { s += total(n) * total(n + 7) - total(s); } catch { s = -7; }
  try { s += total(n) * total(n + 8) - total(s); } catch { s = -8; }
  try { s += total(n) * total(n + 9) - total(s); } catch { s = -9; }
  try { s += total(n) * total(n + 10) - total(s); } catch { s = -10; }
  try { s += total(n) * total(n + 11) - total(s); } catch { s = -11; }
  try { s += total(n) * total(n + 12) - total(s); } catch { s = -12; }
  try { s += total(n) * total(n + 13) - total(s); } catch { s = -13; }
  try { s += total(n) * total(n + 14) - total(s); } catch { s = -14; }
  try { s += total(n) * total(n + 15) - total(s); } catch { s = -15; }
  try { s += total(n) * total(n + 16) - total(s); } catch { s = -16; }
  try { s += total(n) * total(n + 17) - total(s); } catch { s = -17; }
  try { s += total(n) * total(n + 18) - total(s); } catch { s = -18; }
  return s;
}
