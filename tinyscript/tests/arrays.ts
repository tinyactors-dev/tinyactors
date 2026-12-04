function probe(value: any) {
    return value[0];
}

export function main() {
    const sparse = [, undefined, , 17, ,];
    const nested = [[sparse], ["\uD800", 1n]];
    if (sparse.length !== 5 || [].length !== 0 || [,,].length !== 2) return 1;
    if (sparse[0] !== undefined || sparse[1] !== undefined || sparse[3] !== 17) return 2;
    if (nested[0][0] !== sparse || nested[1][1] !== 1n || nested[1][0] !== "\uD800") return 3;
    if (typeof sparse !== "object" || typeof Array !== "function" || !sparse || sparse === []) return 4;
    if (sparse[5] !== undefined || sparse[-1] !== undefined || sparse[NaN] !== undefined) return 5;
    const set = new Set([sparse, sparse, undefined, , 1,]);
    if (set.size !== 3 || !set.has(sparse) || set.has([])) return 6;
    const table = new Map([[sparse, 1], ["k", nested], [sparse, 2], []]);
    if (table.size !== 3 || table.get(sparse) !== 2 || table.get("k") !== nested || !table.has(undefined)) return 7;
    if (probe([false]) !== false || [true ? [2,3] : [1]][0][1] !== 3) return 8;
    if ([1 + 2, Math.max(2, 4), 5][1] !== 4 || [1,2][-0] !== 1) return 9;
    if (0 in sparse || !(1 in sparse) || !(3 in sparse)) return 10;
    const alias = sparse;
    if ((sparse[1] = false ? 0 : "now") !== "now" || alias[1] !== "now") return 11;
    alias[10] = sparse[7] = 18n;
    if (sparse.length !== 11 || 9 in sparse || sparse[10] !== sparse[7]) return 12;
    alias[-1] = 2;
    alias[4294967295] = 3;
    if (sparse.length !== 11 || sparse[-1] !== 2 || sparse[4294967295] !== 3) return 13;
    alias[4294967294] = "last";
    if (sparse.length !== 4294967295 || sparse[4294967294] !== "last") return 14;
    const unique = new Set(sparse);
    if (unique.size !== 5 || !unique.has("last") || unique.has(3)) return 15;
    if ((sparse.length = 2) !== 2 || sparse.length !== 2 || 10 in sparse || 4294967294 in sparse) return 16;
    if (!(-1 in sparse) || !(4294967295 in sparse) || 0 in sparse || sparse[1] !== "now") return 17;
    sparse.length = 10;
    if (7 in sparse || sparse[7] !== undefined || new Set(sparse).size !== 2) return 18;
    const dense: Array<number> = [2,3,4];
    dense.length = 0;
    dense.length = 12;
    if (0 in dense || dense.length !== 12 || !new Set(dense).has(undefined)) return 19;
    const variants = [null, 12, "13", 3n, undefined];
    let sum = 0;
    for (let i = 0; i < variants.length; i++) {
        const observed = variants[i];
        sum += Number(observed ?? 4);
    }
    if (sum !== 36) return 20;
    const pairs = [];
    pairs[2] = [1, "last"];
    pairs[0] = [1, "first"];
    pairs[1] = [1, "middle"];
    if (new Map(pairs).get(1) !== "last") return 21;
    return 0;
}
