export function main() {
    if ((-0).toFixed(2) !== "0.00" || (-0.0001).toFixed(2) !== "-0.00") return 1;
    if ((2.5).toFixed() !== "3" || (-2.5).toFixed() !== "-3" || (1.005).toFixed(2) !== "1.00") return 2;
    if ((9.5).toPrecision(1) !== "1e+1" || (9.5).toExponential(0) !== "1e+1") return 3;
    if ((0.000001).toPrecision(2) !== "0.0000010" || (0.0000001).toPrecision(2) !== "1.0e-7") return 4;
    if ((1000000000000000128).toFixed(0) !== "1000000000000000128" || (1e21).toFixed(50) !== "1e+21") return 5;
    if ((1e-300).toFixed(3) !== "0.000" || (0).toExponential(2) !== "0.00e+0") return 6;
    if ((12.5).toExponential(undefined) !== "1.25e+1" || (12.5).toPrecision() !== "12.5") return 7;
    if (Number.MIN_VALUE.toPrecision(3) !== "4.94e-324" || Number.MAX_VALUE.toExponential() !== "1.7976931348623157e+308") return 8;
    if ((123).toExponential("2") !== "1.23e+2" || (1).toFixed(100).length !== 102) return 9;
    if (NaN.toPrecision(0) !== "NaN" || Infinity.toExponential(101) !== "Infinity") return 10;
    try { Infinity.toFixed(101); return 11; } catch (e) { if (e.name !== "RangeError") return 12; }
    try { (1).toPrecision(0); return 13; } catch (e) { if (e.name !== "RangeError") return 14; }
    try { NaN.toPrecision(1n); return 15; } catch (e) { if (e.name !== "TypeError") return 16; }
    const f = (1).toFixed;
    if (f !== Number.prototype.toFixed || f.name !== "toFixed" || f.length !== 1) return 17;
    if (Reflect.apply(f, 1.25, [1]) !== "1.3" || Number.prototype.toFixed(2) !== "0.00") return 18;
    try { f(1); return 19; } catch (e) { if (e.name !== "TypeError") return 20; }
    try { Reflect.apply(f, {}, [101]); return 21; } catch (e) { if (e.name !== "TypeError") return 22; }
    if (!Object.hasOwn(Number.prototype, "toFixed") || Object.hasOwn(2, "toFixed")) return 23;
    if ((-25).valueOf() !== -25 || Number.prototype.valueOf() !== 0) return 24;
    Number.prototype.toFixed = () => "replaced";
    if ((1).toFixed() !== "replaced" || Reflect.apply(f, 0.125, [2]) !== "0.13") return 25;
    Number.prototype.toFixed = f;
    if ((1)["toFixed"] !== f) return 26;
    if (Object.getPrototypeOf(1) !== Number.prototype || (1).__proto__ !== Number.prototype) return 27;
    if (Number(Number.prototype) !== 0) return 28;
    return 0;
}
