export function main() {
    const source = [, "b", "c"];
    if (source.at(-1) !== "c" || source.at(-3.9) !== undefined || source.at(-4) !== undefined ||
        source.at(3) !== undefined || source.at(undefined) !== undefined || source.at(1.7) !== "b") return 1;
    const at = Array.prototype.at;
    if (at.length !== 1 || at.name !== "at" || [7].at(-1.9) !== 7 || [2].at(-0.2) !== 2 ||
        Reflect.apply(at,"😀",[-1]) !== "\ude00") return 2;
    if ([1].at(Infinity) !== undefined || [1].at(-Infinity) !== undefined || [1].at(NaN) !== 1) return 3;
    Array.prototype[0] = 77;
    const replacement = source.with(-2,"new");
    const reversed = source.toReversed();
    if (source[1] !== "b" || Object.hasOwn(source,0) || source.at(0) !== 77 ||
        replacement === source || replacement[0] !== 77 || !Object.hasOwn(replacement,0) ||
        replacement[1] !== "new" || reversed.length !== 3 || reversed[0] !== "c" ||
        reversed[1] !== "b" || !Object.hasOwn(reversed,2) || reversed[2] !== 77) return 4;
    Array.prototype.length = 0;
    if (!Object.hasOwn(source.with(1,4),0) || !Object.hasOwn(source.toReversed(),2)) return 5;
    const rec = Object.create({2:true,length:"3.5"});
    rec[1] = "one";
    const generic = Reflect.apply([].with,rec,[0]);
    if (generic.length !== 3 || !Object.hasOwn(generic,0) || generic[0] !== undefined || generic[2] !== true) return 6;
    if (Reflect.apply(source.toReversed,rec,[])[0] !== true || Reflect.apply(at,rec,[-1]) !== true) return 7;
    const huge = {length:9007199254740991, 9007199254740990:19};
    if (Reflect.apply(at,huge,[-1]) !== 19) return 8;
    try { Reflect.apply([].toReversed,huge,[]); return 9; } catch(e) { if(e.name !== "RangeError") return 10; }
    try { source.with(-4,1); return 11; } catch(e) { if(e.name !== "RangeError") return 12; }
    try { [].at(1n); return 13; } catch(e) { if(e.name !== "TypeError") return 14; }
    try { Reflect.apply(at,null,[]); return 15; } catch(e) { if(e.name !== "TypeError") return 16; }
    return 0;
}
