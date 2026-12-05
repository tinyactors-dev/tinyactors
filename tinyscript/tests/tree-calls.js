// Direct calls of top-level functions whose arguments do not fit the callee's signature, which go
// through its general entry, and BigInt literals; each in a function the tree lowering takes.
function total(price, quantity) { return price * quantity; }
function label(order) { return "order " + order; }
function fee(amount, rate) { return rate === undefined ? amount : amount + rate; }
function first(id) { return id; }
function isEven(n) { return n === 0 ? true : isOdd(n - 1); }
function isOdd(n) { return n === 0 ? false : isEven(n - 1); }
function cents() { return 1_999n; }
function wide() { return 0xFFFF_FFFF_FFFF_FFFFn; }
function bits() { return 0b1010n + 0o17n; }
function negative() { return -12n; }
function zero() { return 0n; }

export function main() {
    if (total(2, 3) !== 6) return 1;
    if (total("4", 5) !== 20) return 2;
    if (label(7) !== "order 7" || label("A-12") !== "order A-12") return 3;
    if (fee(10) !== 10 || fee(10, 2) !== 12) return 4;
    if (first(3, "extra") !== 3) return 5;
    if (isEven(10) !== true || isOdd(7) !== true) return 6;
    if (cents() !== 1999n || typeof cents() !== "bigint") return 7;
    if (wide() !== 18446744073709551615n || String(wide()) !== "18446744073709551615") return 8;
    if (bits() !== 25n) return 9;
    if (negative() !== -12n || -negative() !== 12n) return 10;
    if (zero() !== 0n || zero() === 0) return 11;
    if (total(2n, 3n) !== 6n) return 12;
    return 0;
}
