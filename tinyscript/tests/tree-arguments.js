// A function's arguments object from the tree (10.4.4.6): the values the call supplied, its
// length, iteration, and a parameter beside it; a generator's arguments too.
function count() { return arguments.length; }
function sum() { let total = 0; for (const value of arguments) total += value; return total; }
function beside(first) { return first + arguments.length; }
function* echo() { for (const value of arguments) yield value; }
export function main() {
    if (count() !== 0 || count(1, 2, 3) !== 3) return 1;
    if (sum(1, 2, 3) !== 6) return 2;
    if (beside(10, 20) !== 12) return 3;
    let text = "";
    for (const value of echo("a", "b")) text += value;
    if (text !== "ab") return 4;
    const stored = count;
    if (stored(4, 5) !== 2) return 5;
    return 0;
}
