// A block's const named like a later function-level const is the block's own: the outer one
// is not read before its declaration, so it stays a typed local rather than a TDZ cell, and the
// typed call below stays direct. Returns 0 when every check holds.
function total(items: any, count: number): number { return count + items.length; }
function measure(items: any, mode: number): any {
    if (mode === 1) { const n = 1; return n; }
    const n = +items.length;
    const count = n > 0 ? n : 0;
    return total(items, count);
}
export function main() {
    if (measure([1, 2], 1) !== 1) return 1;
    if (measure([1, 2], 0) !== 4) return 2;
    return 0;
}
