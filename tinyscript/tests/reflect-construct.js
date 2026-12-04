function Target(a, b) { this.sum = a + b; this.seen = new.target; }
function Other() {}
function ReturnsObject() { return {target: new.target}; }
function ArrowFactory() { return () => new.target; }
export function main() {
    const ordinary = Reflect.construct(Target, [2,3]);
    if (ordinary.sum !== 5 || ordinary.seen !== Target || Object.getPrototypeOf(ordinary) !== Target.prototype) return 1;
    const foreign = Reflect.construct(Target, {0: 6, 1: 9, length: 2}, Other);
    if (foreign.sum !== 15 || foreign.seen !== Other || Object.getPrototypeOf(foreign) !== Other.prototype) return 2;
    const cast = Reflect.construct(ReturnsObject, [], Other);
    if (cast.target !== Other || Object.getPrototypeOf(cast) !== Object.prototype) return 3;
    if (Reflect.construct(ArrowFactory, [], Other)() !== Other) return 4;
    const list = Reflect.construct(Array, [7, 9], Other);
    if (!Array.isArray(list) || list[1] !== 9 || list.length !== 2 || Object.getPrototypeOf(list) !== Other.prototype) return 5;
    Other.prototype = 0;
    if (Object.getPrototypeOf(Reflect.construct(Array, [4], Other)) !== Array.prototype) return 6;
    if (Object.getPrototypeOf(Reflect.construct(Target, [], Other)) !== Object.prototype) return 7;
    const list2 = Reflect.construct(Target, [3,4], Array);
    if (list2.sum !== 7 || Object.getPrototypeOf(list2) !== Array.prototype || Array.isArray(list2)) return 8;
    const bad = () => 1;
    try { Reflect.construct(Target, [], undefined); return 9; } catch (e) { if (e.name !== "TypeError") return 10; }
    try { Reflect.construct(bad, []); return 11; } catch (e) { if (e.name !== "TypeError") return 12; }
    try { Reflect.construct(Target, 3); return 13; } catch (e) { if (e.name !== "TypeError") return 14; }
    try { Reflect.construct(Target, [], bad); return 15; } catch (e) { if (e.name !== "TypeError") return 16; }
    let effects = 0;
    const attempt = () => { effects += 1; return 0; };
    try { Reflect.construct(bad, attempt(), bad, attempt()); return 17; } catch (e) { if (effects !== 2) return 18; }
    return 0;
}
