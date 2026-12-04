export function main() {
    const A = Array;
    if (typeof Array !== "function" || globalThis.Array !== A || A.name !== "Array" || A.length !== 1) return 1;
    const of = A.of;
    const brand = A.isArray;
    if (of.name !== "of" || of.length !== 0 || brand.name !== "isArray" || brand.length !== 1) return 2;
    if (A.prototype.constructor !== A || [].constructor !== A || Object.getPrototypeOf([]) !== A.prototype) return 3;
    if (Object.keys(A).length || !Object.hasOwn(A,"prototype") || !Object.hasOwn(A,"of") ||
        A.propertyIsEnumerable("isArray") || !("of" in A)) return 4;
    if (!brand(A(0)) || !brand(of(8)) || brand(undefined) || brand() || brand({length:5})) return 5;
    const holes = A(4);
    if (holes.length !== 4 || 0 in holes || !brand(A.prototype)) return 6;
    if (A("4")[0] !== "4" || A(undefined).length !== 1 || A(1n)[0] !== 1n ||
        A(2,3,4,5).length !== 4 || of(2)[0] !== 2 || of(undefined).length !== 1) return 7;
    try { A(1.5); return 8; } catch (e) { if(e.name !== "RangeError") return 9; }
    A.of = function (x) { return this === A ? x+1 : 0; };
    if (Array.of(42) !== 43 || of(42)[0] !== 42) return 10;
    A.isArray = () => "replaced";
    if (Array.isArray(7) !== "replaced" || brand(7)) return 11;
    A.of = of; A.isArray = brand;
    A.extra = 17;
    if (Object.keys(A)[0] !== "extra" || Array.extra !== 17) return 12;
    try { A.prototype = {}; return 13; } catch(e) { if(e.name !== "TypeError") return 14; }
    try { A.length = 99; return 15; } catch(e) { if(e.name !== "TypeError") return 16; }
    const replacement = function (n) { return "other" + n; };
    globalThis.Array = replacement;
    if (Array(2) !== "other2" || brand(Array(2)) || [].constructor !== A) return 17;
    Array = 17;
    if (globalThis.Array !== 17 || typeof Array !== "number") return 18;
    Array = A;
    A.prototype.constructor = 42;
    if ([].constructor !== 42 || Array(2).constructor !== 42) return 19;
    A.prototype.constructor = A;
    return 0;
}
