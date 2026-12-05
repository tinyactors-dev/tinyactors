// A dense switch over numbers is one br_table: an earlier case of a key wins, other values go to
// the default, and cases fall through.
function d(x) { switch (x) { case 1: return 10; case 2: return 20; case 3: case 4: return 30; case 2: return 99; case 6: return 60; default: return 0; } }
function e(x) { let r = 0; switch (x) { case 5: r = r + 1; case 6: r = r + 10; break; case 7: r = r + 100; case 8: r = r + 1000; } return r; }
export function main() {
    if (d(1) !== 10 || d(2) !== 20 || d(3) !== 30 || d(4) !== 30 || d(6) !== 60) return 1;
    if (d(5) !== 0 || d(0) !== 0 || d(-0) !== 0 || d(7) !== 0 || d(1.5) !== 0) return 2;
    if (e(5) !== 11 || e(6) !== 10 || e(7) !== 1100 || e(8) !== 1000 || e(9) !== 0) return 4;
    return 0;
}
