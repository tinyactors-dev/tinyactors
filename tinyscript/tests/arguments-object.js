// The arguments object of a strict function: the supplied arguments, past the declared
// parameters too, in an ordinary object tagged Arguments. Returns 0 when every check holds.
function count(a) { return arguments.length * 10 + arguments[1]; }
function first() { const read = () => arguments[0]; return read(); }
function fallback(a, b = arguments.length) { return b; }
function tag() { return Object.prototype.toString.call(arguments); }
function keys() { return Object.keys(arguments).join(); }
function unmapped(a) { a = 9; return arguments[0]; }
function step() { return arguments[Symbol.iterator]().next().value; }
export function main() {
    if (count(1, 2) !== 22) return 1;
    if (first(7) !== 7) return 2;
    if (fallback(1) !== 1 || fallback(1, 5) !== 5) return 3;
    if (tag() !== "[object Arguments]") return 4;
    if (keys(4, 5) !== "0,1") return 5;
    if (unmapped(3) !== 3) return 6;
    if (step(8) !== 8) return 7;
    if (count.length !== 1 || keys.length !== 0) return 8;
    return 0;
}
