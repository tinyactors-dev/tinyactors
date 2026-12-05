// A parameter after a destructured one, captured by a closure, keeps its own type in its slot (a
// number, a boolean, a string, a Set): its cell starts with that value, boxed.
function settle({ id }, amount, paid, label, refunds) {
    return () => `${id}:${amount + 1}:${!paid}:${label.length}:${refunds.has(id)}`;
}
function totals([first], ...rest) { return () => first + rest.length; }
export function main() {
    return settle({ id: 7 }, 41, false, "order", new Set([7]))() + " " + totals([3], 1, 2)();
}
