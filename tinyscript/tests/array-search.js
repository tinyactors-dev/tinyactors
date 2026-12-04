export function main() {
    const a = [, undefined, NaN, -0, 7, 7, 3n, "ab"];
    if (a.indexOf(undefined) !== 1 || a.lastIndexOf(undefined) !== 1 || !a.includes(undefined)) return 1;
    if (a.indexOf(NaN) !== -1 || a.lastIndexOf(NaN) !== -1 || !a.includes(NaN)) return 2;
    if (a.indexOf(0) !== 3 || a.lastIndexOf(+0) !== 3 || a.indexOf("a"+"b") !== 7 ||
        a.indexOf(3) !== -1 || a.indexOf(1n+2n) !== 6) return 3;
    if (a.lastIndexOf(7) !== 5 || a.lastIndexOf(7, undefined) !== -1 || a.lastIndexOf(7, "4.9") !== 4 ||
        a.indexOf(7, -3) !== 5 || a.indexOf(7, -99) !== 4 || a.lastIndexOf(7, -99) !== -1 ||
        a.indexOf(7, Infinity) !== -1 || a.lastIndexOf(7, Infinity) !== 5) return 4;
    if (![1].includes(1, -0.5) || [1].lastIndexOf(1, -1.99) !== 0 || [1].lastIndexOf(1, -2) !== -1) return 5;
    const find = [].indexOf;
    const last = Array.prototype.lastIndexOf;
    const has = [].includes;
    if (find.length !== 1 || has.name !== "includes" || find !== Array.prototype.indexOf ||
        a["indexOf"](7) !== 4 || Object.keys(Array.prototype).length !== 0) return 6;
    const token = {};
    if ([{}, token].indexOf(token) !== 1 || [token].includes({})) return 7;
    const key = Symbol();
    if ([key].indexOf(key) !== 0 || [key].includes(Symbol())) return 8;
    if (!Reflect.apply(has, "a😀z", ["\ud83d"]) || Reflect.apply(last, "baab", ["a"]) !== 2 ||
        Reflect.apply(find, "baab", ["aa"]) !== -1) return 9;
    if (Reflect.apply(find, 19, [19]) !== -1 || Reflect.apply(has, true, [true])) return 10;

    Array.prototype[8] = 4;
    const sparse = Array(4000);
    sparse[3999] = 4;
    if (sparse.indexOf(4) !== 8 || sparse.lastIndexOf(4) !== 3999 ||
        sparse.indexOf(undefined,3990) !== -1 || !sparse.includes(undefined) ||
        sparse.includes(undefined, 3999)) return 11;
    sparse[8] = false;
    if (sparse.indexOf(4) !== 3999 || sparse.lastIndexOf(4,-2) !== -1) return 12;
    const verySparse = Array(4000000000);
    verySparse[3999999999] = "last";
    if (verySparse.indexOf("last",3999999995) !== 3999999999) return 24;
    const proto = {length:9007199254740991, 9007199254740990:"end", 1:false};
    const obj = Object.create(proto);
    obj[1] = "near";
    if (Reflect.apply(last,obj,["end"]) !== 9007199254740990 ||
        Reflect.apply(last,obj,[false,1]) !== -1 || !Reflect.apply(has,obj,[undefined,9007199254740989]) ||
        Reflect.apply(has,obj,[undefined,9007199254740990])) return 13;
    const dup = Object.create({0:1, length:2});
    dup[0] = 2;
    if (!Reflect.apply(has,dup,[undefined]) || Reflect.apply(find,dup,[1]) !== -1) return 14;
    if (Reflect.apply(find,{},[0, Symbol()]) !== -1) return 15;
    try { [1].includes(0,1n); return 16; } catch (e) { if (e.name !== "TypeError") return 17; }
    try { Reflect.apply(find,null,[0]); return 18; } catch (e) { if (e.name !== "TypeError") return 19; }
    try { Reflect.apply(last,{length:Symbol()},[]); return 20; } catch (e) { if (e.name !== "TypeError") return 21; }
    const original = a.includes;
    Array.prototype.includes = () => 37;
    const overridden = a.includes(4);
    Array.prototype.includes = original;
    if (overridden !== 37 || a.includes(4)) return 22;
    a.indexOf = () => 5;
    if (a.indexOf("missing") !== 5 || Reflect.apply(find,a,["missing"]) !== -1) return 23;
    return 0;
}
