export function main() {
    let calls = "";
    const num = {[Symbol.toPrimitive](hint) { calls += hint + ";"; return 5; }};
    if (+num !== 5 || num + 2 !== 7 || num * num !== 25 || !(2 < num) || !(5 == num)) return 1;
    if (calls !== "number;default;number;number;number;default;") return 2;
    if (num == {} || num == null || num == undefined) return 3;
    if (calls !== "number;default;number;number;number;default;") return 4;
    const seq = [];
    const key = {[Symbol.toPrimitive](hint) { seq.push(hint); return Symbol.for("token"); }};
    const table = {[key]:9};
    if (table[key] !== 9 || table[Symbol.for("token")] !== 9 || String(seq) !== "string,string") return 5;
    const left = { valueOf() { seq.push("left"); return {}; }, toString() { seq.push("next"); return "left"; } };
    const right = { valueOf() { seq.push("right"); return 8; } };
    if (left + right !== "left8" || String(seq) !== "string,string,left,next,right") return 6;
    const changing = {toString() { return "before"; }};
    Object.defineProperty(changing, "valueOf", {get() {
        seq.push("get"); changing.toString = () => "after"; return () => ({});
    }});
    if (changing + "" !== "after") return 7;
    const bad = {[Symbol.toPrimitive]: 3, valueOf() { throw 8; }};
    try { +bad; return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    bad[Symbol.toPrimitive] = () => ({});
    try { bad * 2; return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    const fail = {valueOf: 2, toString: () => ({})};
    try { +fail; return 12; } catch (e) { if (e.name !== "TypeError") return 13; }
    const once = {[Symbol.toPrimitive]() { throw 77; }};
    try { once + right; return 14; } catch (e) { if (e !== 77) return 15; }
    let touches = 0;
    const touch = {valueOf() { touches++; return 3; }};
    try { Symbol() * touch; return 16; } catch (e) { if (e.name !== "TypeError" || touches !== 0) return 17; }
    try { null[key]; return 18; } catch (e) { if (e.name !== "TypeError" || String(seq) !== "string,string,left,next,right,get") return 19; }
    // No callable toString, valueOf or @@toPrimitive: a TypeError wherever a built-in converts (7.1.1.1).
    const bare = Object.create(null);
    const conversions = [() => String([bare]), () => [1, bare].join(), () => Number(bare), () => new Date(2020, bare),
        () => Object.assign(new Error(), {message: bare}).toString()];
    for (const convert of conversions) try { convert(); return 20; } catch (e) { if (e.name !== "TypeError") return 21; }
    return 0;
}
