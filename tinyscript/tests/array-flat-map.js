export function main() {
    const flatMap = Array.prototype.flatMap;
    if (typeof flatMap !== "function" || flatMap.length !== 1 || flatMap.name !== "flatMap") return 1;
    const seen = [];
    const out = [1, , 3].flatMap(function (v, i, list) { seen.push(i, list.length, this.k); return [v, [v * 10]]; }, {k: "t"});
    if (out.length !== 4 || out[0] !== 1 || out[1][0] !== 10 || out[2] !== 3 || seen.join() !== "0,3,t,2,3,t") return 2;
    if (["a", "b"].flatMap(s => s + s).join() !== "aa,bb") return 3;
    const borrowed = flatMap.call({length: 2, 0: 4, 1: [5, 6]}, x => x);
    if (borrowed.join() !== "4,5,6") return 4;
    try { [1].flatMap(1); return 5; } catch (e) { if (e.name !== "TypeError") return 6; }
    const order = [];
    const thrown = [1, 2, 3];
    try { thrown.flatMap(v => { order.push(v); if (v === 2) throw new RangeError("stop"); return v; }); return 7; }
    catch (e) { if (e.name !== "RangeError" || order.join() !== "1,2") return 8; }
    /* A borrowed member of the five-parameter set runs on the wide visitor too. */
    if (Array.prototype.every.call({length: 2, 0: 1, 1: 2}, v => v > 0) !== true) return 9;
    /* A spread array with holes and a getter, a long one, and a proxy read through its has trap. */
    const holey = [7, , 9];
    Object.defineProperty(holey, 3, {get() { return 10; }});
    if ([0].flatMap(() => holey).join() !== "7,9,10") return 10;
    const long = []; for (let i = 0; i < 300; i++) long.push(i);
    const spread = [1, 2].flatMap(() => long);
    if (spread.length !== 600 || spread[599] !== 299) return 11;
    const asked = [];
    const proxy = new Proxy([5, 6, 7], {has(target, key) { asked.push(typeof key + key); return key !== "1" && "yes"; }});
    if ([0].flatMap(() => proxy).join() !== "5,7" || asked.join() !== "string0,string1,string2") return 12;
    return 0;
}
