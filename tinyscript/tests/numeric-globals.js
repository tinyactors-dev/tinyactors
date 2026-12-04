export function main() {
    if (Number.parseInt !== parseInt || Number.parseFloat !== parseFloat) return 1;
    const parse = parseInt;
    if (parse.length !== 2 || parse.name !== "parseInt" || parseFloat.length !== 1) return 2;
    if (typeof isFinite !== "function" || !Object.hasOwn(globalThis, "isFinite")) return 3;
    if (globalThis.parseInt !== parse || Reflect.apply(parse, null, ["101", 2]) !== 5) return 4;
    if (parse() === 0 || !Number.isNaN(parseInt()) || !Number.isNaN(parseFloat(""))) return 5;
    if (parseInt("010") !== 10 || parseInt("+0xF", 16) !== 15 || parseInt("0b11") !== 0) return 6;
    if (parseInt("\ufeff-ffzz", 16) !== -255 || parseInt("zz", 36) !== 1295) return 7;
    if (parseInt("100", "4294967298") !== 4 || !isNaN(parseInt("0x", 16))) return 8;
    if (parseInt([42], 8) !== 34 || parseFloat([3.5]) !== 3.5 || parseFloat(123n) !== 123) return 9;
    if (parseFloat("0x10") !== 0 || parseFloat("12e+oops") !== 12 || parseFloat(".5e1tail") !== 5) return 10;
    if (1 / parseFloat("-0e2x") !== -Infinity || 1 / parseInt("-0z") !== -Infinity) return 11;
    if (parseFloat("Infinity!") !== Infinity || parseFloat("-1e9999") !== -Infinity) return 12;
    if (parseInt("9007199254740993") !== 9007199254740992 || parseInt("9007199254740995") !== 9007199254740996) return 13;
    if (parseInt("1000000000000081", 16) !== 1152921504606847232) return 14;
    if (!isNaN() || isNaN([]) || !isNaN("13x") || !isFinite(null) || isFinite(undefined) || isFinite(Infinity)) return 15;
    try { isFinite(1n); return 16; } catch (e) { if (e.name !== "TypeError") return 17; }
    try { isNaN(Symbol()); return 18; } catch (e) { if (e.name !== "TypeError") return 19; }
    try { parseInt("123", 8n); return 20; } catch (e) { if (e.name !== "TypeError") return 21; }
    try { parseFloat(Symbol()); return 22; } catch (e) { if (e.name !== "TypeError") return 23; }
    parseInt = () => 99;
    if (globalThis.parseInt("10") !== 99 || Number.parseInt("10") !== 10 || parse("10") !== 10) return 24;
    parseInt = parse;
    const original = Number;
    function replace() { globalThis.Number = () => 70; return 6; }
    if (Number(replace()) !== 6 || Number(1) !== 70) return 25;
    delete globalThis.Number;
    try { const missing = Number; return 26; } catch (e) { if (e.name !== "ReferenceError") return 27; }
    Object.defineProperty(globalThis, "Number", {get() { return original; }, configurable: true});
    if (Number("8") !== 8) return 28;
    return 0;
}
