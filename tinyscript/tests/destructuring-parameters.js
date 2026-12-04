// Parameter patterns, initializers and rest parameters. Returns 0 when every check holds.
function g(a, b = 2) { return a + b; }
function h(first, ...r) { return r.length * 10 + first; }
function k({ x, y = 3 }, [z] = [4]) { return x + y + z; }
const arrow = (p = 5, { q } = { q: 6 }) => p * q;
const later = (a, b = a + 1) => a * b;
const capture = ({ v }) => () => v;
export function main() {
    if (g(1) !== 3 || g(1, 5) !== 6) return 1;
    if (h(7) !== 7 || h(7, 8, 9) !== 27) return 2;
    if (k({ x: 1 }) !== 8 || k({ x: 1, y: 1 }, [1]) !== 3) return 3;
    if (arrow() !== 30 || arrow(2) !== 12) return 4;
    if (later(3) !== 12) return 5;
    if (capture({ v: 9 })() !== 9) return 6;
    if (g.length !== 1 || h.length !== 1 || k.length !== 1) return 7;
    const f = (...all) => all.join(",");
    if (f(1, 2, 3) !== "1,2,3" || f() !== "") return 8;
    return 0;
}
