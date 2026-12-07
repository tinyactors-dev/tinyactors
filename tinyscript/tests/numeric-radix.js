export function main() {
    if ((-0).toString(3) !== "0" || (255).toString("16") !== "ff" || (-2.25).toString(2.9) !== "-10.01") return 1;
    if ((1e21).toString() !== "1e+21" || (0.25).toString(undefined) !== "0.25") return 2;
    if ((1 / 3).toString(3) !== "0.1" || (0.125).toString(5) !== "0.030303030303030303030303") return 3;
    if (Number.MIN_VALUE.toString(2).length !== 1076 || Number.MAX_VALUE.toString(2).length !== 1024) return 4;
    if (Infinity.toString(36) !== "Infinity" || NaN.toString(3) !== "NaN" || (-Infinity).toString(2) !== "-Infinity") return 5;
    const number = Number.prototype.toString;
    const bigint = BigInt.prototype.toString;
    if ((10n).toString !== bigint || (10).toString !== number || bigint === number || bigint.length !== 0) return 6;
    if (Reflect.apply(number, Number.prototype, [2]) !== "0" || String(Number.prototype) !== "0") return 7;
    if (Reflect.apply(bigint, 1295n, [36]) !== "zz" || (-255n).toString(16) !== "-ff" || (0n).toString(2) !== "0") return 8;
    if (((-1n << 257n) + 1n).toString(36) !== "-crebgom451846hbi7tre10ofgijs06b39w51sf0da86q6f3ncv") return 9;
    if (BigInt.prototype.valueOf.length !== 0 || (512n).valueOf() !== 512n || Object.getPrototypeOf(1n) !== BigInt.prototype) return 10;
    try { Reflect.apply(bigint, 1, [1]); return 11; } catch (e) { if (e.name !== "TypeError") return 12; }
    try { BigInt.prototype.valueOf(); return 13; } catch (e) { if (e.name !== "TypeError") return 14; }
    try { (2n).toString(NaN); return 15; } catch (e) { if (e.name !== "RangeError") return 16; }
    try { NaN.toString(37); return 17; } catch (e) { if (e.name !== "RangeError") return 18; }
    try { (2).toString(2n); return 19; } catch (e) { if (e.name !== "TypeError") return 20; }
    try { (2n).toString(Symbol()); return 21; } catch (e) { if (e.name !== "TypeError") return 22; }
    BigInt.prototype.toString = () => "changed";
    if ((2n).toString() !== "changed" || String(2n) !== "2") return 23;
    BigInt.prototype.toString = bigint;
    if (Reflect.apply(BigInt.prototype.valueOf, -1n, []) !== -1n) return 24;
    // With an odd radix, parity depends on the entire significand.
    if ((1.5).toString(3) !== "1.111111111111111111111111111111111") return 25;
    if ((1.5).toString(5) !== "1.22222222222222222222223") return 26;
    return 0;
}
