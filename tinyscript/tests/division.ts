function quotient(a: bigint, b: bigint): bigint { return a / b; }
function remainder(a: number, b: number): number { return a % b; }

export function main() {
    if (quotient(-31n, 7n) !== -4n || -31n % 7n !== -3n) return 1;
    if (quotient(31n, -7n) !== -4n || 31n % -7n !== 3n) return 2;
    if (quotient(3n, 9n) !== 0n || 3n % 9n !== 3n) return 3;
    if (-49n % 7n !== 0n || 0n % 7n !== 0n) return 4;
    // The top divisor words alone overestimate the first quotient digit.
    let a = 0x800000000000000000000001ffffffffn;
    let b = 0x800000000000000000000002n;
    if (a / b !== 0xffffffffn || a % b !== 0x800000000000000000000001n) return 5;
    let part = a;
    part /= b;
    a %= b;
    if (part * b + a !== 0x800000000000000000000001ffffffffn) return 6;
    if (1 / remainder(-6, 3) !== -Infinity || 1 / remainder(-0, 3) !== -Infinity) return 7;
    if (!Number.isNaN(remainder(Infinity, 2)) || !Number.isNaN(remainder(2, 0))) return 8;
    if (remainder(-1.5, Infinity) !== -1.5 || remainder(-5.5, 2) !== -1.5) return 9;
    if (remainder(Number.MAX_VALUE, Number.MIN_VALUE) !== 0) return 10;
    let n = 19.25;
    n %= 4;
    if (n !== 3.25 || 1 + 8 % 3 * 2 !== 5) return 11;
    return 0;
}
