// p2-control: a labeled if left by break, and five exits through one finally (return, break,
// continue, throw, return after an assignment) and the loop's own end.
function labeled(a) { let r = 1; L: if (a) { r = 2; break L; } return r; }
function exits(x) {
    let log = 0;
    for (let i = 0; i < 10; i++) {
        try {
            if (x === 1) return 10;
            if (x === 2) break;
            if (x === 3) continue;
            if (x === 4) throw 7;
            if (x === 5) { log = log + 100; return 20; }
        } finally { log = log + 1; }
        if (x === 6) return log;
    }
    return log;
}
export function main() {
    if (labeled(1) !== 2 || labeled(0) !== 1) return 1;
    if (exits(1) !== 10 || exits(2) !== 1 || exits(3) !== 10 || exits(5) !== 20 || exits(6) !== 1) return 2;
    let caught = 0;
    try { exits(4); } catch (e) { caught = e; }
    if (caught !== 7) return 3;
    return 0;
}
