function raise(a: any): number { throw a; }
function cleanup(x: any, what: number) {
  try {
    try {
      if (what === 1) return x;
      if (what === 2) throw x;
      return 123;
    } catch (e) {
      x.c = 1;
      throw e;
    } finally { x.n = x.n + 1; }
  } finally { x.n = x.n + 2; if (what === 3) return "replaced"; }
}
export function main() {
  const x = {n: 0, c: 0};
  if (cleanup(x,1) !== x || x.n !== 3 || x.c !== 0) return 1;
  try { cleanup(x,2); return 2; } catch (e) { if(e !== x || x.n !== 6 || x.c !== 1) return 3; }
  if (cleanup(x,3) !== "replaced" || x.n !== 9) return 4;
  let rounds = 0;
  let steps = 0;
  for(let i=0; i<10; i++) {
    try {
      try {
        rounds++;
        if (i===1) continue;
        if (i===3) break;
      } finally { steps += 1; }
      rounds += 1;
    } finally { steps += 2; }
  }
  if (rounds !== 6 || steps !== 12) return 5;
  try { try { return 12; } finally { raise(x); } } catch (e) { if (x !== e) return 6; }
  return 0;
}
