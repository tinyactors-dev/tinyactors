export function main() {
    const from = Array.from;
    if (from.length !== 1 || from.name !== "from") return 1;
    const copy = from([1, , 3]);
    if (copy.length !== 3 || copy[1] !== undefined || !(1 in copy) || copy.join() !== "1,,3") return 2;
    if (from("abc").join("-") !== "a-b-c" || from("😀x").length !== 2) return 3;
    const map = new Map([["a", 1], ["b", 2]]);
    const entries = from(map);
    if (entries.length !== 2 || entries[1][0] !== "b" || entries[1][1] !== 2) return 4;
    if (from(map.keys()).join() !== "a,b" || from(new Set([3, 3, 4])).join() !== "3,4") return 5;
    if (from([5, 6].entries())[1].join() !== "1,6" || from([7, 8].keys()).join() !== "0,1") return 6;
    const record = {length: 3, 0: "x", 2: "z"};
    const like = from(record);
    if (like.length !== 3 || like[0] !== "x" || !(1 in like) || like[1] !== undefined) return 7;
    if (from({}).length !== 0 || from(5).length !== 0 || !Array.isArray(from({length: 2}))) return 8;
    const source = [1, 2];
    if (from(source) === source) return 9;
    try { from(null); return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    try { from([], 5); return 12; } catch (e) { if (e.name !== "TypeError") return 13; }
    try { from({length: 2 ** 32}); return 14; } catch (e) { if (e.name !== "RangeError") return 15; }
    if (from.call(undefined, [1]).length !== 1 || from.call({}, "ab").length !== 2) return 16;
    // Another constructor makes the result: with the length for an array-like, none for an iterable.
    function Ledger(size) { this.size = size; }
    const ledger = from.call(Ledger, { length: 2, 0: "a", 1: "b" }, (entry, index) => entry + index);
    if (!(ledger instanceof Ledger) || ledger.size !== 2 || ledger.length !== 2 || ledger[1] !== "b1") return 17;
    const batch = from.call(Ledger, new Set(["x", "y"]));
    if (batch.size !== undefined || batch.length !== 2 || batch[0] !== "x") return 18;
    class Orders extends Array {}
    if (!(Orders.from([1, 2], (n) => n * 10) instanceof Orders) || Orders.from([1, 2], (n) => n * 10).join() !== "10,20") return 19;
    return 0;
}
