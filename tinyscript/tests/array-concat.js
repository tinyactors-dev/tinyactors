export function main() {
    const concat = Array.prototype.concat;
    if (typeof concat !== "function" || concat.length !== 1 || concat.name !== "concat") return 1;
    if (Object.getOwnPropertyDescriptor(Array.prototype, "concat").enumerable) return 2;
    const joined = concat.call([1, , 3], [4], 5, [[6]]);
    if (joined.length !== 6 || 1 in joined || joined[5][0] !== 6 || joined[3] !== 4) return 3;
    const boxed = concat.call("ab", "c");
    if (boxed.length !== 2 || typeof boxed[0] !== "object" || boxed[1] !== "c") return 4;
    const spreadable = {length: 2, 0: "x", 1: "y", [Symbol.isConcatSpreadable]: true};
    if (concat.call([], spreadable).join() !== "x,y") return 5;
    const kept = [7, 8];
    kept[Symbol.isConcatSpreadable] = false;
    const nested = [0].concat(kept);
    if (nested.length !== 2 || nested[1] !== kept) return 6;
    const method = "concat";
    if ([1][method]([2], 3).join() !== "1,2,3" || Reflect.apply(concat, [1], [[2]]).join() !== "1,2") return 7;
    try { concat.call(null); return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    const huge = {length: 2 ** 53 - 1, [Symbol.isConcatSpreadable]: true};
    try { [1].concat(huge); return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    const big = {length: 2 ** 32, [Symbol.isConcatSpreadable]: true};
    try { [].concat(big); return 12; } catch (e) { if (e.name !== "RangeError") return 13; }
    return 0;
}
