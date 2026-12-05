// Assignment and update of locals, and the binary operators, lowered from the tree through the IR
// (src/lower-tree-expression.c). main is not (an if), so each kind calls the other.
function assign(a) { let b = 0; b = a * 2; return b; }
function chain(a) { let b = 0; let c = 0; c = b = a + 1; return b + c; }
function compound(a) { let n = 1; n += a; n -= 1; n *= 3; n /= 2; n %= 5; n **= 2; return n; }
function dynamic(x) { let y; y = x; y++; let z; z = y++; z += "!"; let w; w = y; w--; --w; return z + "," + y + "," + w; }
function bits(a) { let n = a; n <<= 2; n |= 1; n &= 13; n ^= 6; n >>= 1; n >>>= 0; return (n << 3) | (a & 1) ^ 2; }
function counter(n) { let i = 0; i++; ++i; i--; let j = i++; let k = --i; return i * 100 + j * 10 + k; }
function loose(x) { let y = x; y++; return y; }
function before(x) { let y = x; let z = y++; return z; }
function shifts(a) { return (a >> 1) + (a >>> 28) + (-a >> 1); }
function power(a, b) { return a ** b % 7; }
function arithmetic(a, b) { return a - b * 2 / 4 + a % b; }
function strict(a, b) { return (a === b) + "," + (a !== b) + "," + (a == b) + "," + (a != b); }
function relational(a, b) { return (a < b) + "," + (a >= b); }
function nul(a) { return (a === null) + "," + (a == null); }
export function main() {
    if (assign(21) !== 42) return 1;
    if (chain(1) !== 4) return 2;
    if (compound(3) !== 20.25) return 3;
    if (dynamic("5") !== "6!,7,5" || dynamic(1n) !== "2!,3,1") return 14;
    if (bits(7) !== 43) return 4;
    if (counter(0) !== 111) return 5;
    if (loose("5") !== 6) return 6;
    if (before("7") !== 7 || typeof before("7") !== "number") return 7;
    if (shifts(-8) !== -4 + 15 + 4) return 8;
    if (power(3, 3) !== 6) return 9;
    if (arithmetic(7, 3) !== 7 - 1.5 + 1) return 10;
    if (strict(1, "1") !== "false,true,true,false") return 11;
    if (relational("a", "b") !== "true,false") return 12;
    if (nul(null) !== "true,true" || nul(undefined) !== "false,true" || nul(0) !== "false,false") return 13;
    return 0;
}
