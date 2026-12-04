function result(it) { return it.next(); }
function step(it) { return it.next; }

export function main() {
    const it = Array.of(23).values();
    if (it.next().value !== 23 || !it.next().done) return 1;
    const entries = Array.prototype.entries;
    const values = Array.prototype.values;
    if (values !== [].values || values.name !== "values" || values.length !== 0) return 2;
    const parent = {1:"inherited"};
    const borrowed = Object.create(parent);
    borrowed.length = 1;
    borrowed[0] = 9;
    const pairs = Reflect.apply(entries, borrowed, []);
    const first = result(pairs);
    if (first.done || first.value[0] !== 0 || first.value[1] !== 9) return 3;
    borrowed.length = 2;
    if (pairs.next().value[1] !== "inherited" || !pairs.next().done) return 4;
    borrowed.length = 4;
    if (!pairs.next().done) return 5;
    const chars = Reflect.apply(values, "😀", []);
    if (chars.next().value !== "\ud83d" || chars.next().value !== "\ude00" || !chars.next().done) return 6;
    const arrayNext = it.next;
    const m = new Map([[2,3]]);
    const mapIt = m.keys();
    const mapNext = step(mapIt);
    if (arrayNext !== pairs.next || arrayNext === mapNext || mapNext.name !== "next" || mapNext.length !== 0) return 7;
    try { Reflect.apply(mapNext,it,[]); return 8; } catch(e) { if(e.name !== "TypeError") return 9; }
    try { Reflect.apply(arrayNext,mapIt,[]); return 10; } catch(e) { if(e.name !== "TypeError") return 11; }
    if (Reflect.apply(mapNext,mapIt,[]).value !== 2) return 12;
    const own = [];
    own.values = () => 55;
    if (own.values() !== 55) return 13;
    return 0;
}
