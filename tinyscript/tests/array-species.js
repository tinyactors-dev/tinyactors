class Series extends Array {}
class Result {
    constructor(n) {
        this.requested = n;
        this.length = 99;
    }
}

export function main() {
    const key = Symbol.species;
    const desc = Object.getOwnPropertyDescriptor(Array, key);
    if (!desc.configurable || desc.enumerable || desc.set !== undefined || desc.get.name !== "get [Symbol.species]") return 1;
    if (desc.get.call(7) !== 7 || Array[key] !== Array || Series[key] !== Series) return 2;
    const series = new Series(3);
    series[1] = 4;
    const derived = series.map(v=>v*2);
    if (!(derived instanceof Series) || derived.length !== 3 || 0 in derived || derived[1] !== 8) return 3;
    let seen = "";
    const ctor = { get [key]() { seen += "s"; return Result; } };
    Object.defineProperty(series, "constructor", {get(){ seen += "c"; return ctor; },configurable:true});
    const result = Array.prototype.map.call(series, v => { seen += "m"; return v+1; });
    if (seen !== "csm" || !(result instanceof Result) || result.requested !== 3 || result[1] !== 5 || 0 in result) return 4;
    seen = "";
    const selected = series.filter(v=>{ seen += "f"; return true; });
    if (seen !== "csf" || !(selected instanceof Result) || selected.requested !== 0 || selected[0] !== 4 || 99 in selected) return 5;
    const source = [1];
    let calls = 0;
    source.constructor = {[key]:null};
    if (!Array.isArray(source.map(v=>v))) return 6;
    source.constructor = {[key]:17};
    try { source.map(v=>{++calls; return v;}); return 7; } catch (e) { if (!(e instanceof TypeError) || calls) return 8; }
    source.constructor = null;
    try { source.filter(v=>{++calls; return true;}); return 9; } catch(e) { if (!(e instanceof TypeError) || calls) return 10; }
    const borrowed = {0:7, length:1, get constructor(){throw 42;}};
    if (Array.prototype.map.call(borrowed,v=>v)[0] !== 7) return 11;
    const frozen = Object.freeze({});
    source.constructor = {[key]: function(){ return frozen; }};
    try { source.map(v=>v); return 12; } catch(e) { if (!(e instanceof TypeError)) return 13; }
    const dst = {};
    let setters = 0;
    Object.defineProperty(dst, "0", {set(v){++setters;}, configurable:true});
    source.constructor = {[key]: function(){ return dst; }};
    if (source.map(v=>v+8) !== dst || dst[0] !== 9 || setters) return 14;
    const index = Object.getOwnPropertyDescriptor(dst, "0");
    if (!index.configurable || !index.enumerable || !index.writable || index.value !== 9) return 15;
    Object.defineProperty(Array, key, {get(){++calls; return Result;}, configurable:true});
    const custom = [2].filter(v=>v>0);
    Object.defineProperty(Array, key, desc);
    if (!(custom instanceof Result) || custom[0] !== 2 || calls !== 1) return 16;
    // flatMap's species; a constructor whose result is a primitive leaves its new object; a refusal
    // mid-loop stops the loop there; map's ArrayCreate past 2^32 - 1 before any call.
    const flat = Series.from([1, 2]).flatMap(v => [v, -v]);
    if (!(flat instanceof Series) || flat.join() !== "1,-1,2,-2") return 17;
    source.constructor = {[key]: function(n){ this.made = n; return 5; }};
    const made = source.map(v => v + 1);
    if (made.made !== 1 || made[0] !== 2) return 18;
    source.constructor = {[key]: function(){ return Object.preventExtensions({}); }};
    calls = 0;
    try { [1, 2].concat().filter.call(Object.assign([1, 2], {constructor: source.constructor}), () => ++calls > 0); return 19; }
    catch (e) { if (!(e instanceof TypeError) || calls !== 1) return 20; }
    calls = 0;
    try { Array.prototype.map.call({length: 2 ** 32}, () => ++calls); return 21; } catch (e) { if (!(e instanceof RangeError) || calls) return 22; }
    // A receiver whose length C does not read: a proxy's traps in order (length, then has and get
    // per index, every index's get for find), a String object, a length getter read before the
    // callback's check, a proxy of an array keeping map's result an array.
    const order = [];
    const traced = new Proxy({length: 3, 0: "a", 2: "c"}, {
        has(t, k) { order.push("h" + String(k)); return k in t; },
        get(t, k) { order.push("g" + String(k)); return t[k]; },
    });
    if (JSON.stringify(Array.prototype.map.call(traced, v => v + "!")) !== '["a!",null,"c!"]') return 23;
    if (order.join() !== "glength,h0,g0,h1,h2,g2") return 24;
    order.length = 0;
    if (Array.prototype.findLast.call(traced, v => v === "a") !== "a" || order.join() !== "glength,g2,g1,g0") return 25;
    if (Array.prototype.filter.call(new String("xyz"), c => c !== "y").join("") !== "xz") return 26;
    let read = false;
    try { Array.prototype.forEach.call({get length() { read = true; return 1; }}, 7); return 27; }
    catch (e) { if (!(e instanceof TypeError) || !read) return 28; }
    const doubled = Array.prototype.map.call(new Proxy([1, 2], {}), v => v * 2);
    if (!Array.isArray(doubled) || doubled.join() !== "2,4") return 29;
    // An Array method on a typed array reads it as an array-like: an index past a shrunk buffer's
    // end is absent (skipped), and map's result is an array.
    const buffer = new ArrayBuffer(4, {maxByteLength: 8});
    const bytes = new Uint8Array(buffer);
    bytes.set([5, 6, 7, 8]);
    const visited = [];
    Array.prototype.forEach.call(bytes, (v, i) => { visited.push(v); if (i === 0) buffer.resize(2); });
    if (visited.join() !== "5,6") return 30;
    const mapped = Array.prototype.map.call(bytes, v => v + 1);
    if (!Array.isArray(mapped) || mapped.join() !== "6,7") return 31;
    return 0;
}
