// The functions above main are lowered from their tree through the IR (src/lower-tree.c): parameters,
// locals, number and string literals, arithmetic, comparison, return and direct calls. main and
// branchy are not (an if), so each kind calls the other.
function add(a, b) { return a + b; }
function scale(x) { const k = 3; let y = x * k; y = y - 1; return y / 2; }
function less(a, b) { return a < b; }
function same(a, b) { return a === b; }
function loose(a, b) { return a == b; }
function greet(name) { return "hello, " + name; }
function nothing() { return; }
function unset() { let v; return v; }
function twice(x) { return add(x, x); }
function viaToken(x) { return branchy(x) + 1; }
function branchy(x) { if (x > 0) return x; return -x; }
function mixed(a, b) { return (a + b) * (a - b) % 7; }
export function main() {
    if (add(2, 3) !== 5) return 1;
    if (add("a", 1) !== "a1") return 2;
    if (scale(5) !== 7) return 3;
    if (!less(1, 2) || less(2, 1) || !less("a", "b")) return 4;
    if (!same(1, 1) || same(1, "1")) return 5;
    if (!loose(1, "1") || loose(1, 2)) return 6;
    if (greet("tree") !== "hello, tree") return 7;
    if (nothing() !== undefined || unset() !== undefined) return 8;
    if (twice(21) !== 42 || twice("ab") !== "abab") return 9;
    if (viaToken(-4) !== 5) return 10;
    if (mixed(9, 2) !== 77 % 7) return 11;
    return 0;
}
