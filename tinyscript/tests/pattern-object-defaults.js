// Object literals as defaults in every pattern position, the shorthand-with-initializer shape
// ({x = 1} = o) in assignments, the names anonymous functions take from such a default, and an
// assignment pattern that writes a const. Returns 0 when every check holds.
function declarations() { const { a = { x: 1 } } = {}; const [b = { y: 2 }] = []; return a.x + b.y; }
function assignments() {
    let x, y, z;
    ({ x = { k: 1 } } = {});
    ({ a: { y = 2 } = {} } = {});
    [{ z = 3 }] = [{}];
    return x.k + y + z;
}
function heads() { let s = 0, z; for ({ z = { v: 4 } } of [{}, { z: { v: 5 } }]) s += z.v; return s; }
function parameters({ v = { m: 4 } } = {}) { return v.m; }
const arrow = ({ v = { m: 6 } }) => v.m;
function caught() { try { throw {}; } catch ({ e = { n: 7 } }) { return e.n; } }
function names() {
    let c, d, e;
    ({ c = function () {} } = {});
    [d = () => 1] = [];
    ({ e = class {} } = {});
    const { f = function () {} } = {};
    return c.name + d.name + e.name + f.name;
}
function present() { let count = 0, x; ({ x = count++ } = { x: 0 }); return count * 10 + x; }
function constant() {
    const c = 1;
    let log = "";
    try { ({ c = (log += "d", 5) } = {}); } catch (error) { return error instanceof TypeError && log === "d" && c === 1; }
    return false;
}
export function main() {
    if (declarations() !== 3) return 1;
    if (assignments() !== 6) return 2;
    if (heads() !== 9) return 3;
    if (parameters() !== 4 || parameters({ v: { m: 1 } }) !== 1) return 4;
    if (arrow({}) !== 6) return 5;
    if (caught() !== 7) return 6;
    if (names() !== "cdef") return 7;
    if (present() !== 0) return 8;
    if (!constant()) return 9;
    return 0;
}
