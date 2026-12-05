// Six exits through one for-of, each closing its iterator: return, break, continue, throw, and a
// break and a continue to the enclosing loop's label.
function exitsOf(x) {
    let n = 0;
    outer: for (let k = 0; k < 2; k++) {
        for (const v of "abc") {
            n = n + 1;
            if (x === 1) return n;
            if (x === 2) break;
            if (x === 3) continue;
            if (x === 4) throw n;
            if (x === 5) break outer;
            if (x === 6) continue outer;
        }
    }
    return n;
}
export function main() {
    if (exitsOf(1) !== 1) return 1;
    if (exitsOf(2) !== 2) return 2;
    if (exitsOf(3) !== 6) return 3;
    let thrown = 0;
    try { exitsOf(4); } catch (e) { thrown = e; }
    if (thrown !== 1) return 4;
    if (exitsOf(5) !== 1) return 5;
    if (exitsOf(6) !== 2) return 6;
    return 0;
}
