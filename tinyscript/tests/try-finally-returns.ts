// A typed function may end with a try whose block and handler return: its finally runs, and nothing
// completes after the statement.
let active = 0;
function charge(total: number): boolean {
  active++;
  try { return total > 10; } finally { active--; }
}
function refund(total: number): number {
  try { if (total < 0) throw new RangeError("negative"); return total; } catch (error) { return 0; } finally { active += 10; }
}
console.log(charge(20), charge(5), active, refund(-1), refund(7), active);
