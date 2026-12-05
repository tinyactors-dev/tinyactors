// Parameters with defaults, patterns and a rest, lowered from the tree.
function fallback(a, b = 2) { return a + b; }
function later(a, b = a * 10) { return b; }
function picked({ order, total = 0 }) { return order + ":" + total; }
function listed([first, , third]) { return first + third; }
function rest(head, ...tail) { return head + tail.length; }
function restPattern(...[x, y]) { return x - y; }
function kept(count = 1) { const add = () => count + 1; return add(); }

export function main() {
    if (fallback(1) !== 3 || fallback(1, 5) !== 6 || fallback(1, undefined) !== 3) return 1;
    if (later(4) !== 40 || later(4, 1) !== 1) return 2;
    if (picked({ order: "o1" }) !== "o1:0" || picked({ order: "o2", total: 5 }) !== "o2:5") return 3;
    if (listed([1, 2, 3]) !== 4) return 4;
    if (rest(1) !== 1 || rest(1, 2, 3) !== 3) return 5;
    if (restPattern(9, 4) !== 5) return 6;
    if (kept() !== 2 || kept(5) !== 6) return 7;
    return 0;
}
