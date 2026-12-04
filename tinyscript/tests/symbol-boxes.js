function replacement() { return 73; }
export function main() {
    const S = globalThis.Symbol, proto = S.prototype;
    if (S !== Symbol || S.name !== "Symbol" || S.length !== 0 || proto.constructor !== S) return 1;
    const value = S("a\u0000\ud800"), box = Object(value);
    if (Object.getPrototypeOf(value) !== proto || Object.getPrototypeOf(box) !== proto ||
        value.valueOf() !== value || box.valueOf() !== value) return 2;
    if (box.description !== "a\u0000\ud800" || value.toString() !== "Symbol(a\u0000\ud800)") return 3;
    const desc = Object.getOwnPropertyDescriptor(proto, "description");
    if (desc.set !== undefined || !desc.configurable || desc.enumerable || desc.get.name !== "get description" ||
        desc.get.call(S()) !== undefined || desc.get.call(Object(S(""))) !== "") return 4;
    const primitive = Object.getOwnPropertyDescriptor(proto, S.toPrimitive);
    if (primitive.writable || primitive.enumerable || !primitive.configurable ||
        primitive.value.length !== 1 || primitive.value.name !== "[Symbol.toPrimitive]" ||
        primitive.value.call(box, "number") !== value) return 5;
    if (!Function.prototype.toString.call(primitive.value).includes("[Symbol.toPrimitive]")) return 29;
    const keys = [S.asyncIterator, S.hasInstance, S.isConcatSpreadable, S.iterator, S.match, S.matchAll, S.replace,
                  S.search, S.species, S.split, S.toPrimitive, S.toStringTag, S.unscopables, S.dispose, S.asyncDispose];
    const names = ["asyncIterator", "hasInstance", "isConcatSpreadable", "iterator", "match", "matchAll", "replace",
                  "search", "species", "split", "toPrimitive", "toStringTag", "unscopables", "dispose", "asyncDispose"];
    for (let i=0; i<keys.length; i++) {
        const d=Object.getOwnPropertyDescriptor(S, names[i]);
        if (!d || d.value !== keys[i] || typeof d.value !== "symbol" || d.writable || d.enumerable || d.configurable) return 6;
    }
    const symbolFor = S.for, keyFor = S.keyFor;
    if (keyFor(symbolFor("abc")) !== "abc" || keyFor(value) !== undefined || symbolFor() !== symbolFor("undefined")) return 7;
    const obj = {[box]: 9};
    if (obj[value] !== 9 || Reflect.get(obj, box) !== 9 || Object.getOwnPropertySymbols(obj)[0] !== value) return 8;
    if (Object.prototype.toString.call(box) !== "[object Symbol]" || JSON.stringify(box) !== "{}") return 9;
    try { String(box); return 10; } catch(e) { if (e.name !== "TypeError") return 11; }
    try { S(value); return 12; } catch(e) { if (e.name !== "TypeError") return 13; }
    try { symbolFor(value); return 14; } catch(e) { if (e.name !== "TypeError") return 15; }
    try { keyFor(box); return 16; } catch(e) { if (e.name !== "TypeError") return 17; }
    try { new S(); return 18; } catch(e) { if (e.name !== "TypeError") return 19; }
    try { proto.valueOf(); return 20; } catch(e) { if (e.name !== "TypeError") return 21; }
    try { desc.get.call(Object.create(proto)); return 22; } catch(e) { if (e.name !== "TypeError") return 23; }
    const text = proto.toString;
    proto.toString = replacement;
    if (value.toString() !== 73 || box.toString() !== 73 || text.call(value) !== "Symbol(a\u0000\ud800)") return 24;
    proto.toString = text;
    globalThis.Symbol = replacement;
    if (Symbol() !== 73 || Symbol.iterator !== undefined || typeof S() !== "symbol") return 25;
    globalThis.Symbol = S;
    if (!Reflect.deleteProperty(proto, S.toStringTag) || Object.prototype.toString.call(value) !== "[object Object]") return 26;
    Object.defineProperty(proto, S.toStringTag, {value:"token", configurable:true});
    if (Object.prototype.toString.call(value) !== "[object token]" || Object.prototype.toString.call(box) !== "[object token]") return 27;
    if (!Reflect.deleteProperty(proto, S.toPrimitive) || String(box) !== "Symbol(a\u0000\ud800)") return 28;
    return 0;
}
