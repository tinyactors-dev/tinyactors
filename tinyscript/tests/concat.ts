function change(list) { list[0] = 4; return 5; }
function combine(list, extra) { return list.concat(extra); }

export function main() {
    const member = {};
    const list = [1,,member];
    const out = list.concat(2, [], undefined, change(list));
    if (out.length !== 6 || out[0] !== 4 || 1 in out || out[2] !== member ||
        out[3] !== 2 || !(4 in out) || out[4] !== undefined || out[5] !== 5) return 1;
    const copy = combine(list, []);
    if (copy === list || copy.length !== 3 || 1 in copy) return 2;
    const keep = [1,2];
    keep[Symbol.isConcatSpreadable] = false;
    const wrapped = [].concat(keep);
    if (wrapped[0] !== keep || wrapped.length !== 1) return 3;
    const parent = {[Symbol.isConcatSpreadable]: true, 0: 7, 1: 9};
    const record = Object.create(parent);
    record[0] = 8;
    record.length = 4;
    const spread = combine(["a"], record);
    if (spread.length !== 5 || spread[1] !== 8 || spread[2] !== 9 || 3 in spread) return 4;
    const overridden = [1];
    overridden["concat"] = function(a,b) { return this[0] + a + b; };
    if (overridden.concat(3,5) !== 9) return 5;
    const sparse = Array(4000000000);
    sparse[3999999999] = 42;
    const big = [].concat(sparse, 3);
    if (big.length !== 4000000001 || big[3999999999] !== 42 || big[4000000000] !== 3 || 0 in big) return 6;
    try { return sparse.concat(sparse); } catch (e) { if(e.name !== "RangeError") return 7; }
    const huge = {[Symbol.isConcatSpreadable]: true, length: 9007199254740990};
    try { return [].concat(huge, 1, 2); } catch (e) { if(e.name !== "TypeError") return 8; }
    return 0;
}
