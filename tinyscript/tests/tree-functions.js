// Functions lowered from the tree (src/lower-tree-function.c) that hold nested functions: each
// nested function is a unit of its own, so its parent only makes its closure. main is not lowered
// from the tree (an if), so token-compiled code calls what the tree made.
function adder() { return (a, b) => a + b; }
function labelled() { return function label(text) { return "[" + text + "]"; }; }
function counter() { return function* () { yield 1; yield 2; }; }
function later() { return async () => 7; }
function hoisted() { const early = inner; function inner(x) { return x * 2; } return early; }
function two() { function a() { return "a"; } function b() { return "b"; } return b; }
// Closures over the parent's bindings: cells, which the parent and the closure share.
function bound(x) { return () => x + 1; }
function local() { const k = 10; return (y) => y + k; }
function recursive(n) { function down(m) { return m === 0 ? "done" : down(m - 1); } return down; }
function both() { let shared = 1; const read = () => shared; return read; }
export function main() {
    if (adder()(2, 3) !== 5) return 1;
    if (labelled()("x") !== "[x]" || labelled().name !== "label") return 2;
    let total = 0;
    for (const value of counter()()) total += value;
    if (total !== 3) return 3;
    if (!(later()() instanceof Promise)) return 4;
    if (hoisted()(21) !== 42 || hoisted().name !== "inner") return 5;
    if (two()() !== "b") return 6;
    if (bound(4)() !== 5 || local()(5) !== 15) return 7;
    if (recursive()(3) !== "done") return 8;
    if (both()() !== 1) return 9;
    return 0;
}
