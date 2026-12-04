function eq(a: any, b: any) { return a == b; }
export function main() {
    if (undefined != null || false == null || 0 == null || null == "") return 1;
    if (!eq(false, " 0 ") || !eq("", 0) || eq("3 apples", 3)) return 2;
    if (!eq("0x20000000000001", 9007199254740993n) || eq(9007199254740993n, 9007199254740992)) return 3;
    if (eq(2n, 2.5) || eq(Infinity, 123n) || eq("2.0", 2n) || !eq(true, 1n)) return 4;
    const token = Symbol("id");
    if (eq(token, "id") || eq(token, 0n) || !eq(token, token) || eq(token, Symbol("id"))) return 5;
    const row = {};
    if (eq(row, {}) || !eq(row, row) || !eq(row, "[object Object]") || eq(row, [])) return 6;
    if (!eq([1], true) || !eq(false, []) || !eq([2], 2n) || eq([], null)) return 7;
    if (NaN == NaN || -0 != 0 || !eq(null, undefined) || eq(1, undefined)) return 8;
    const bare = Object.create(null);
    if (eq(bare, null) || eq([], bare) || !eq(bare, bare)) return 9;
    let calls = 0;
    function next() { calls++; return calls; }
    if (next() == next() || calls !== 2) return 10;
    return 0;
}
