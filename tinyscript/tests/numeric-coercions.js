function id(x) { return x; }

export function main() {
    if ("12" / true !== 12 || null - false !== 0 || 8 % "3" !== 2) return 1;
    if (1 / -id("0") !== -Infinity || -id(3n) !== -3n || -null !== 0) return 2;
    if (BigInt.asIntN(-0.5, 1n) !== 0n || BigInt.asUintN("3", "12") !== 4n) return 3;
    // Two string products in one sum: each keeps its own register.
    const thousands = "3", hundreds = "5";
    if (thousands * 1000 + hundreds * 100 !== 3500 || thousands * 1000 - hundreds * 100 !== 2500) return 38;
    // Remainder and power of two dynamic Numbers: the sign of a zero remainder is the dividend's.
    const four = id(-4), two = id(2);
    if (id(-7) % two !== -1 || id(5.5) % two !== 1.5 || 1 / (four % two) !== -Infinity || !Number.isNaN(two % id(0)) ||
        id(7) % id(-Infinity) !== 7 || two ** id(-1) !== 0.5 || four ** id(0.5) === four ** id(0.5) || two ** id(10) !== 1024) return 39;

    let calls = 0;
    function later(n) { ++calls; return n; }
    try { 1n - later(1); return 4; } catch (e) { if (e.name !== "TypeError" || calls !== 1) return 5; }
    try { +"x"; +1n; return 6; } catch (e) { if (e.name !== "TypeError") return 7; }
    try { -id(Symbol()); return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    try { Symbol() + later(""); return 10; } catch (e) { if (e.name !== "TypeError" || calls !== 2) return 11; }
    try { "" + Symbol(); return 12; } catch (e) { if (e.name !== "TypeError") return 13; }
    try { Number(Symbol()); return 14; } catch (e) { if (e.name !== "TypeError") return 15; }
    try { id(1n) >>> 1n; return 16; } catch (e) { if (e.name !== "TypeError") return 17; }
    try { id(8n) / 0n; return 18; } catch (e) { if (e.name !== "RangeError") return 19; }
    try { BigInt.asIntN(-1, Symbol()); return 20; } catch (e) { if (e.name !== "RangeError") return 21; }
    try { BigInt.asUintN(8n, 1n); return 22; } catch (e) { if (e.name !== "TypeError") return 23; }
    try { BigInt.asIntN(Infinity, 1n); return 24; } catch (e) { if (e.name !== "RangeError") return 25; }
    try { BigInt.asUintN(0, undefined); return 26; } catch (e) { if (e.name !== "TypeError") return 27; }
    try { BigInt.asUintN(8, 1); return 28; } catch (e) { if (e.name !== "TypeError") return 29; }
    try { BigInt(); return 30; } catch (e) { if (e.name !== "TypeError") return 31; }
    try { BigInt(null); return 32; } catch (e) { if (e.name !== "TypeError") return 33; }
    try { BigInt(Symbol()); return 34; } catch (e) { if (e.name !== "TypeError") return 35; }
    try { Reflect.apply(() => 0, null, {length: 1n}); return 36; } catch (e) { if (e.name !== "TypeError") return 37; }
    return 0;
}
