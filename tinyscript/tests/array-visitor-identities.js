export function main() {
    const proto = Array.prototype;
    const map = Reflect.get(proto, "m" + "ap");
    const md = Object.getOwnPropertyDescriptor(proto, "map");
    if (md.value !== map || md.enumerable || !md.writable || !md.configurable) return 1;
    const names = ["forEach", "map", "filter", "some", "every", "find", "findLast", "findIndex", "findLastIndex", "reduce", "reduceRight"];
    for (let i=0; i<names.length; ++i) {
        const f = proto[names[i]];
        if (typeof f !== "function" || f.name !== names[i] || f.length !== 1) return 2;
    }
    const source = Object.create({1:4});
    source[2] = 6;
    source.length = 3.8;
    const context = {factor:3};
    const output = Reflect.apply(map, source, [function(v, i, src) {
        return src === source && this === context ? this.factor * v + i : -1;
    }, context]);
    if (output.length !== 3 || 0 in output || output[1] !== 13 || output[2] !== 20) return 3;
    const chars = map.call("ab", (ch, i, s) => typeof s === "object" ? ch + i : "unboxed");
    if (chars[0] !== "a0" || chars[1] !== "b1") return 4;
    const nested = map.bind([2,4])(v => map.call([v], x => x+3)[0]);
    if (nested[0] !== 5 || nested[1] !== 7) return 5;
    const reverse = proto.reduceRight;
    if (reverse.call({0:"a", 2:"b", length:3}, (acc,v)=>acc+v) !== "ba") return 6;
    if (reverse.call([], (acc,v)=>v, undefined) !== undefined) return 7;
    let failures = 0;
    try { reverse.call([], (acc,v)=>v); } catch (e) { if (e instanceof TypeError) ++failures; }
    try { map.call(null, v=>v); } catch (e) { if (e instanceof TypeError) ++failures; }
    try { map.call([], 7); } catch (e) { if (e instanceof TypeError) ++failures; }
    if (failures !== 3) return 8;
    proto.map = proto.some;
    if ([1].map(v=>v>0) !== true || map.call([1], v=>2*v)[0] !== 2) return 9;
    delete proto.map;
    if ([1].map !== undefined) return 10;
    try { [1].map(v=>v); return 11; } catch (e) { if (!(e instanceof TypeError)) return 12; }
    proto.map = map;
    if ([1].map(v=>v+3)[0] !== 4) return 13;
    // A species-default result receives own elements regardless of the inherited setter.
    let sets = 0;
    Object.defineProperty(proto, "0", {set(v){ ++sets; }, configurable:true});
    const p = proto.push;
    proto.push = () => { ++sets; };
    const filtered = [3].filter(v=>v>2);
    const mapped = map.call({0:4,length:1}, v=>v+3);
    proto.push = p;
    delete proto[0];
    if (sets || filtered.length !== 1 || filtered[0] !== 3 || mapped[0] !== 7) return 14;
    const called = [];
    const borrowed = { get length(){ called.push("length"); return 2; }, get 0(){ called.push("get"); return 4; } };
    const got = map.call(borrowed, v=>{ called.push("callback"); return v; });
    if (called.length !== 3 || called[0] !== "length" || called[1] !== "get" || called[2] !== "callback" || got[0] !== 4) return 15;
    return 0;
}
