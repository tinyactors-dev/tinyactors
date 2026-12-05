// An arrow reads its enclosing function's arguments object, through any depth of arrows.
function charge(amount) {
    const count = () => arguments.length;
    const fee = () => () => arguments[1];
    return count() * 10 + fee()();
}
class Ledger {
    entries() { return [1, 2].map(() => arguments.length); }
}
function* receipts() { yield (() => arguments[0])(); }
function same() { return [() => arguments, () => arguments]; }
export function main() {
    if (charge(5, 3) !== 23) return 1;
    if (new Ledger().entries("a", "b", "c").join() !== "3,3") return 2;
    if (receipts("r1").next().value !== "r1") return 3;
    const [left, right] = same(9);
    if (left() !== right() || left()[0] !== 9) return 4;
    return 0;
}
