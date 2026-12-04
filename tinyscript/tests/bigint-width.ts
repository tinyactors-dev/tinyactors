export function main() {
    if (BigInt.asUintN(8, -1n) !== 255n || BigInt.asIntN(8, 255n) !== -1n) return 1;
    if (BigInt.asIntN(1, true) !== -1n || BigInt.asUintN("3", "12") !== 4n) return 2;
    if (BigInt.asIntN(64, 9223372036854775808n) !== -9223372036854775808n) return 3;
    if (BigInt.asUintN(65, -4294967296n) !== 36893488143124135936n) return 4;
    if (BigInt.asIntN(33, -8589934593n) !== -1n || BigInt.asIntN(33, -8589934592n) !== 0n) return 5;
    if (BigInt.asIntN(-0.75, -100n) !== 0n || BigInt.asUintN(NaN, 123n) !== 0n) return 6;
    if (BigInt.asIntN(9007199254740991, -3n) !== -3n || BigInt.asUintN(9007199254740991, 0n) !== 0n) return 7;
    let calls = 0;
    function next() { calls++; return 17n; }
    if (BigInt.asUintN(4.9, next(), next()) !== 1n || calls !== 2) return 8;
    if (BigInt.asUintN([4], ["-3"]) !== 13n) return 9;
    return 0;
}
