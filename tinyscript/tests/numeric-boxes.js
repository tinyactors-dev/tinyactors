export function main() {
    const n = new Number("123.5");
    const b = Object(123456789012345678901234567890123456789n);
    if (typeof n !== "object" || typeof b !== "object" || Object(n) !== n || new Object(b) !== b) return 1;
    if (n.valueOf() !== 123.5 || n.toFixed(1) !== "123.5" || Reflect.apply(Number.prototype.toString, n, [2]) !== "1111011.1") return 2;
    if (b.valueOf() !== 123456789012345678901234567890123456789n || b.toString(16) !== "5ce0e9a56015fec5aadfa328ae398115") return 3;
    if (Object.getPrototypeOf(n) !== Number.prototype || Object.getPrototypeOf(b) !== BigInt.prototype) return 4;
    if ((new Number).valueOf() !== 0 || !Number.isNaN(new Number(undefined).valueOf()) || 1 / new Number(-0) !== -Infinity) return 5;
    if ((new Number(9007199254740993n)).valueOf() !== 9007199254740992 || Number(b) !== Number(b.valueOf())) return 6;
    if (String(n) !== "123.5" || String(b) !== "123456789012345678901234567890123456789") return 7;
    n.label = "boxed";
    if (n.label !== "boxed" || n + 1 !== 124.5 || BigInt(Object(11)) !== 11n || Object(40n) + 2n !== 42n) return 8;
    if (Object.getOwnPropertyNames(b).length !== 0 || Object.keys(n).length !== 1 || Object(1) === Object(1)) return 9;
    if (Reflect.apply(Object.prototype.toString, n, []) !== "[object Number]" ||
        Reflect.apply(Object.prototype.toString, b, []) !== "[object BigInt]") return 10;
    if (JSON.stringify([new Number(1.5), new Number(Infinity)]) !== "[1.5,null]") return 11;
    if (JSON.stringify({123: "x", a: 42}, [new Number(123)]) !== '{"123":"x"}') return 12;
    try { JSON.stringify({b}); return 13; } catch (e) { if (e.name !== "TypeError") return 14; }
    try { new BigInt(); return 15; } catch (e) { if (e.name !== "TypeError") return 16; }
    try { Reflect.apply(Number.prototype.valueOf, Object.create(Number.prototype), []); return 17; }
    catch (e) { if (e.name !== "TypeError") return 18; }
    try { Reflect.apply(BigInt.prototype.valueOf, n, []); return 19; } catch (e) { if (e.name !== "TypeError") return 20; }
    Object.setPrototypeOf(n, null);
    if (Reflect.apply(Number.prototype.valueOf, n, []) !== 123.5 || Reflect.apply(Object.prototype.toString, n, []) !== "[object Number]") return 21;
    Object.setPrototypeOf(b, null);
    if (Reflect.apply(BigInt.prototype.valueOf, b, []) !== 123456789012345678901234567890123456789n ||
        Reflect.apply(Object.prototype.toString, b, []) !== "[object Object]") return 22;
    if (Object.getPrototypeOf(Object()) !== Object.prototype || Object(null) === Object(undefined)) return 23;
    const overridden = Object(12);
    overridden.valueOf = null;
    if (overridden + 3 !== "123" || Number(overridden) !== 12 || JSON.stringify(overridden) !== "12") return 24;
    let effects = 0;
    const touch = () => { effects = 1; return 0; };
    try { new BigInt(touch()); return 25; } catch (e) { if (effects !== 1 || e.name !== "TypeError") return 26; }
    return 0;
}

export function storeBoxes() {
    // Drop the inputs before the embedding test collects and compacts this realm.
    globalThis.savedInteger = Object(0x123456789abcedf0123456789abcedf0123456789abcn);
    globalThis.savedNumber = new Number(-0);
    globalThis.savedBoolean = Object(false);
    globalThis.savedSymbol = Object(Symbol("saved"));
    globalThis.savedString = Object("short" + 3);
    globalThis.savedChar = new String("a".charAt(0));
    globalThis.savedPoint = Object(String.fromCodePoint(0x1fab2));
    globalThis.savedInteger.note = "kept";
    return 0;
}

export function inspectBoxes() {
    if (globalThis.savedInteger.valueOf() !== 0x123456789abcedf0123456789abcedf0123456789abcn) return 1;
    if (globalThis.savedInteger.note !== "kept" || 1 / globalThis.savedNumber.valueOf() !== -Infinity) return 2;
    if (globalThis.savedString[5] !== "3" || globalThis.savedString.valueOf() !== "short3") return 3;
    if (globalThis.savedChar[0] !== "a" || globalThis.savedPoint[1] !== "\udeb2") return 4;
    if (globalThis.savedBoolean.valueOf() !== false || Object.getPrototypeOf(globalThis.savedBoolean) !== Boolean.prototype) return 5;
    if (globalThis.savedSymbol.description !== "saved" || globalThis.savedSymbol[Symbol.toPrimitive]() !== globalThis.savedSymbol.valueOf()) return 6;
    return 0;
}
