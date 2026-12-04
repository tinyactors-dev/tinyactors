export function main() {
    const fromEntries = Object.fromEntries;
    if (fromEntries.length !== 1 || fromEntries.name !== "fromEntries") return 1;
    const object = fromEntries([["a", 1], ["b", 2], ["a", 3]]);
    if (Object.keys(object).join() !== "a,b" || object.a !== 3 || object.b !== 2) return 2;
    if (Object.getPrototypeOf(object) !== Object.prototype) return 3;
    const symbol = Symbol("s");
    const keyed = fromEntries([[1, "one"], [symbol, "s"], [true, "t"]]);
    if (keyed["1"] !== "one" || keyed[symbol] !== "s" || keyed.true !== "t") return 4;
    const descriptor = Object.getOwnPropertyDescriptor(keyed, "1");
    if (!descriptor.writable || !descriptor.enumerable || !descriptor.configurable) return 5;
    const map = new Map([["x", 10], ["y", 20]]);
    const copy = fromEntries(map);
    if (copy.x !== 10 || copy.y !== 20) return 6;
    if (fromEntries(map.entries()).y !== 20 || Object.keys(fromEntries([])).length !== 0) return 7;
    if (fromEntries([{0: "k", 1: "v"}]).k !== "v" || fromEntries([["only"]]).only !== undefined) return 8;
    try { fromEntries(null); return 9; } catch (e) { if (e.name !== "TypeError") return 10; }
    try { fromEntries([1]); return 11; } catch (e) { if (e.name !== "TypeError") return 12; }
    try { fromEntries({}); return 13; } catch (e) { if (e.name !== "TypeError") return 14; }
    const round = fromEntries(Object.entries({p: 1, q: [2]}));
    if (round.p !== 1 || round.q[0] !== 2) return 15;
    return 0;
}
