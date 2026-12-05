// Closures in a parameter list: a default that makes a function, a default that calls one, and
// closures that read and write the parameters. Returns 0 when every check holds.
const thrower = function ([x = (function () { throw new RangeError("default"); })()]) { return x; };
function made(a = () => 2) { return a(); }
function called([x = (function () { return 3; })()]) { return x; }
function reads(x = 1, a = () => x) { x = 5; return a(); }
function writes(x, a = () => { x = 7; }) { a(); return x; }
function thisless(a = function () { return this; }) { return a(); }
const arrow = ({ v = () => 4 }) => v();
function named(f = function () {}, g = () => 0) { return f.name + g.name; }
export function main() {
    try { thrower([undefined]); return 1; } catch (error) { if (!(error instanceof RangeError)) return 2; }
    if (thrower([9]) !== 9) return 3;
    if (made() !== 2 || made(() => 6) !== 6) return 4;
    if (called([undefined]) !== 3) return 5;
    if (reads() !== 5) return 6;
    if (writes(1) !== 7) return 7;
    if (thisless() !== undefined) return 8;
    if (arrow({}) !== 4) return 9;
    if (named() !== "fg") return 10;
    return 0;
}
