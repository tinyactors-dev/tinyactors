// Member reads of an enum whose object never escapes or changes fold to their constants; a read
// before the declaration has run still throws the TypeError tsc's emit throws, and an enum written
// through any, or passed away, keeps its run-time reads. tests/cases/ compares the output with
// tsc's under Node (tests/enum-folding.expected).
function early() { try { return Status.Paid; } catch (error) { return (error as Error).name; } }
const before = early();
enum Status { Draft, Paid = 5 }
function late() { return Status.Paid + Status["Draft"]; }
const after = Status.Paid * 2;
enum Shared { A = 1, B = 2 }
(Shared as any).A = 7;
enum Passed { X = 3 }
function mutate(target: any) { target.X = 9; }
mutate(Passed);
console.log(before, late(), after, Shared.A, Passed.X, Status[Status.Paid]);
