// A function that calls itself by its name, directly and through a loop, in a function the tree
// lowering takes.
function factorial(n) { return n <= 1 ? 1 : n * factorial(n - 1); }
function show(value, level) {
    if (!Array.isArray(value)) return String(value);
    if (level > 3) return "[Array]";
    const parts = [];
    for (const item of value) parts.push(show(item, level + 1));
    return "[" + parts.join(", ") + "]";
}
function countdown(n, seen) { if (n === 0) return seen; return countdown(n - 1, seen + 1); }

export function main() {
    if (factorial(5) !== 120 || factorial(1) !== 1) return 1;
    if (show([1, [2, [3]]], 0) !== "[1, [2, [3]]]") return 2;
    if (show([[[[[1]]]]], 0) !== "[[[[[Array]]]]]") return 3;
    if (countdown(50, 0) !== 50) return 4;
    return 0;
}
