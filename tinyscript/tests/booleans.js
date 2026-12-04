function Alternate() {}
function Replacement(v) { return v === 9 ? 7 : 6; }
export function main() {
    const B = Boolean;
    if (B !== globalThis.Boolean || B.name !== "Boolean" || B.length !== 1) return 1;
    if (B() !== false || B(0) || B(-0) || B(NaN) || B("") || B(null) || B(undefined) || B(0n)) return 2;
    if (!B(-2) || !B("false") || !B([]) || !B(Symbol("x")) || !B(1n)) return 3;
    const box = new B(0);
    if (!B(box) || box.valueOf() !== false || box.toString() !== "false" || Object.getPrototypeOf(box) !== B.prototype) return 4;
    if (Object.getPrototypeOf(true) !== B.prototype || B.prototype.constructor !== B || B.prototype.valueOf() !== false) return 5;
    if (false.toString() !== "false" || true.valueOf() !== true || Object(true).valueOf() !== true) return 6;
    if (Object.prototype.toString.call(box) !== "[object Boolean]" || String(box) !== "false") return 7;
    const read = B.prototype.valueOf, text = B.prototype.toString;
    if (read.name !== "valueOf" || read.length !== 0 || text.name !== "toString") return 8;
    if (Reflect.apply(read, true, []) !== true || Reflect.apply(text, box, []) !== "false") return 9;
    const foreign = Reflect.construct(B, [3], Alternate);
    if (Object.getPrototypeOf(foreign) !== Alternate.prototype || Reflect.apply(read, foreign, []) !== true) return 10;
    Alternate.prototype = 0;
    if (Object.getPrototypeOf(Reflect.construct(B, [], Alternate)) !== B.prototype) return 11;
    const imposter = Object.create(B.prototype);
    try { imposter.valueOf(); return 12; } catch (e) { if (e.name !== "TypeError") return 13; }
    B.prototype.toString = () => "changed";
    if (true.toString() !== "changed" || box.toString() !== "changed") return 14;
    B.prototype.toString = text;
    box.valueOf = () => true;
    if (JSON.stringify(box) !== "false" || JSON.stringify(new B(2)) !== "true") return 15;
    const hostile = { [Symbol.toPrimitive]() { throw 42; } };
    if (!B(hostile) || !(new B(hostile)).valueOf()) return 16;
    globalThis.Boolean = Replacement;
    if (Boolean(9) !== 7 || B(9) !== true) return 17;
    globalThis.Boolean = B;
    return 0;
}
