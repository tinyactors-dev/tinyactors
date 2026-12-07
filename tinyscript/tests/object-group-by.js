export function main() {
    if (typeof Object.groupBy !== "function" || Object.groupBy.length !== 2) return 1;
    const byParity = Object.groupBy([1, 2, 3, 4, 5], (v, i) => (v % 2 ? "odd" : "even") + (i < 0 ? "!" : ""));
    if (Object.getPrototypeOf(byParity) !== null || byParity.odd.join() !== "1,3,5" || byParity.even.join() !== "2,4") return 2;
    if (Object.keys(byParity).join() !== "odd,even") return 3;
    const counts = Object.groupBy("abca", c => c);
    if (counts.a.length !== 2 || counts.c[0] !== "c") return 4;
    let closed = 0;
    const iterable = {[Symbol.iterator]() {
        let n = 0;
        return {next() { n++; return {value: n, done: n > 3}; }, return() { closed++; return {}; }};
    }};
    try { Object.groupBy(iterable, v => { if (v === 2) throw new RangeError("stop"); return "k"; }); return 5; }
    catch (e) { if (e.name !== "RangeError" || closed !== 1) return 6; }
    // An object key is converted to a property key; what the conversion throws closes the iterator too.
    const tiers = Object.groupBy([1, 2, 3], v => ({toString() { return v > 1 ? "gold" : "basic"; }}));
    if (tiers.gold.join() !== "2,3" || tiers.basic.join() !== "1") return 12;
    try { Object.groupBy(iterable, v => ({toString() { throw new SyntaxError("key"); }})); return 13; }
    catch (e) { if (e.name !== "SyntaxError" || closed !== 2) return 14; }
    try { Object.groupBy(null, v => v); return 7; } catch (e) { if (e.name !== "TypeError") return 8; }
    try { Object.groupBy([1], 1); return 9; } catch (e) { if (e.name !== "TypeError") return 10; }
    const point = {toString() { return "point"; }};
    if (point.toLocaleString() !== "point" || Object.prototype.toLocaleString.call(7) !== "7") return 11;
    return 0;
}
