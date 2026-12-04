export function main() {
    if (BigInt(" \uFEFF-00017\u3000") !== -17n || BigInt(" +00083") !== 83n) return 1;
    if (BigInt("") !== 0n || BigInt("\t\n") !== 0n || BigInt("-0") !== 0n) return 2;
    if (BigInt("0o777") !== 511n || BigInt("0b10101") !== 21n || BigInt("0xdeadBEEF") !== 3735928559n) return 3;
    if (BigInt(true) !== 1n || BigInt(false) !== 0n || BigInt(-0) !== 0n || BigInt(-42) !== -42n) return 4;
    if (BigInt(0x10000000) !== 268435456n || BigInt(123456789012345n) !== 123456789012345n) return 5;
    if (Number(BigInt(Number.MAX_VALUE)) !== Number.MAX_VALUE || Number(BigInt(-Number.MAX_VALUE)) !== -Number.MAX_VALUE) return 6;
    if (BigInt(Number(9007199254740993n)) !== 9007199254740992n ||
        BigInt(Number(-9007199254740995n)) !== -9007199254740996n) return 7;
    if (Number() !== 0 || !Number.isNaN(Number(undefined)) || Number(null) !== 0 || Number(true) !== 1) return 8;
    if (Boolean() || Boolean(Number.NaN) || !Boolean("abc") || !Boolean(new Set()) || Boolean(0n)) return 9;
    const set = new Set();
    if (BigInt("123", set.add(1)) !== 123n || Number(123n, set.add(2)) !== 123 || set.size !== 2) return 10;
    let half = 1n;
    for (let bit = 0; bit < 970; bit++) half += half;
    const midpoint = BigInt(Number.MAX_VALUE) + half;
    if (Number(midpoint - 1n) !== Number.MAX_VALUE || Number(midpoint) !== Infinity) return 11;
    if (Number(-midpoint) !== -Infinity || Number(0b1010) !== 10 || 0o77 !== 63) return 12;
    return 0;
}
