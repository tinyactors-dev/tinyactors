export function main() {
    const a = [10, 9, 1, 100];
    if (a.sort() !== a || a.join() !== "1,10,100,9") return 1;
    const b = ["b", undefined, "a", , "c"];
    b.sort();
    if (b.length !== 5 || b[0] !== "a" || b[2] !== "c" || b[3] !== undefined || !Object.hasOwn(b, 3) || Object.hasOwn(b, 4)) return 2;
    const pairs = [[2, "x"], [1, "y"], [2, "a"], [1, "b"]].map(p => ({key: String(p[0]), name: p[1], toString() { return this.key; }}));
    const high = String.fromCharCode(0xffff), pair = String.fromCharCode(0xd83d, 0xde00);
    const words = [pair, high, "z"].sort();
    if (words[0] !== "z" || words[1] !== pair || words[2] !== high) return 3;
    const stable = ["b1", "a1", "b2", "a2"].map(s => [s[0], s]);
    stable.sort();
    if (stable[0][1] !== "a1" || stable[3][1] !== "b2") return 4;
    const rec = {length: 3, 0: "c", 2: "a"};
    Array.prototype.sort.call(rec);
    if (rec[0] !== "a" || rec[1] !== "c" || Object.hasOwn(rec, 2)) return 5;
    const t = [3, , 1];
    const sorted = t.toSorted();
    if (sorted.join() !== "1,3," || !Object.hasOwn(sorted, 2) || t[0] !== 3) return 6;
    try { [1].sort(1); return 7; } catch (e) { if (e.name !== "TypeError") return 8; }
    try { [1].toSorted(null); return 9; } catch (e) { if (e.name !== "TypeError") return 10; }
    if (Array.prototype.sort.length !== 1 || Array.prototype.toSorted.length !== 1 || pairs.length !== 4) return 11;
    // A comparator with a receiver that is no plain array: an array-like's holes deleted after its
    // undefined values, an element getter and setter each called once, a frozen receiver's write a
    // TypeError, a proxy's get trap for toSorted, a length's valueOf.
    const cmp = (a, b) => a - b;
    const like = {length: 5, 0: 3, 1: undefined, 2: 1, 4: 2};
    Array.prototype.sort.call(like, cmp);
    if (like[0] !== 1 || like[2] !== 3 || !(3 in like) || like[3] !== undefined || 4 in like) return 12;
    const log = [];
    const g = [5, 4, 3];
    Object.defineProperty(g, 1, {get() { log.push("get"); return 9; }, set(v) { log.push("set" + v); }, configurable: true});
    g.sort(cmp);
    if (log.join() !== "get,set5" || g[0] !== 3 || g[2] !== 9) return 13;
    try { Array.prototype.sort.call(Object.freeze({length: 2, 0: 2, 1: 1}), cmp); return 14; }
    catch (e) { if (!(e instanceof TypeError)) return 15; }
    const traps = [];
    const proxied = new Proxy([3, 1, 2], {get(t, k) { if (typeof k === "string") traps.push(k); return t[k]; }});
    if (Array.prototype.toSorted.call(proxied, cmp).join() !== "1,2,3" || traps.join() !== "length,0,1,2") return 16;
    const sized = {length: {valueOf() { return 2; }}, 0: "y", 1: "x"};
    Array.prototype.sort.call(sized, (a, b) => a < b ? -1 : 1);
    if (sized[0] + sized[1] !== "xy") return 17;
    return 0;
}
