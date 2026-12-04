function describe(value: unknown) { return String(value); }
function plus(a: any, b: any) { return a + b; }
export function main() {
    if (String() !== "" || String(-0) !== "0" || String(0.1) !== "0.1") return 1;
    if (String(5e-324) !== "5e-324" || String(1e-6) !== "0.000001" || String(1e-7) !== "1e-7") return 2;
    if (String(1e21) !== "1e+21" || String(1e20) !== "100000000000000000000") return 3;
    if (String(1000000000000000128) !== "1000000000000000100" || String(Number.MAX_VALUE) !== "1.7976931348623157e+308") return 4;
    if (describe(null) !== "null" || describe(undefined) !== "undefined" || describe(true) !== "true") return 5;
    if (String(-Infinity) !== "-Infinity" || String(NaN) !== "NaN" || String(Infinity) !== "Infinity") return 6;
    const n = -182736455678901234567890123456789012345n;
    if (String(n) !== "-182736455678901234567890123456789012345" || n + 2n !== -182736455678901234567890123456789012343n) return 7;
    const a = [1,,null,undefined,[2,3],false,"\uD800"];
    if (describe(a) !== "1,,,,2,3,false,\uD800") return 8;
    const b = [1]; const c = [b,4];
    b.push(c, b, 7);
    if (String(b) !== "1,,4,,7" || String([c,c]) !== "1,,,7,4,1,,,7,4") return 9;
    if (String(new Map()) !== "[object Map]" || describe(new Set().keys()) !== "[object Set Iterator]") return 10;
    if (Number([]) !== 0 || +[1] !== 1 || BigInt(["123"]) !== 123n) return 11;
    if (plus(4n,3n) !== 7n || plus(9,8) !== 17 || plus(false,null) !== 0 || !Number.isNaN(plus(undefined,1))) return 12;
    if ("r" + 2 !== "r2" || 1n + "23" !== "123" || true + 1 !== 2 || plus([1],[2,3]) !== "12,3") return 13;
    if (String(1, a.push(9)) !== "1" || a.length !== 8 || typeof String !== "function") return 14;
    const order = [1];
    if (plus(order, order.push(2)) !== "1,22") return 15;
    return 0;
}
