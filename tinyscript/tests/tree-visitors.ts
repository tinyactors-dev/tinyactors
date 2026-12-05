// The array methods' visitors lowered from the library's tree (ta_compile_visitor), with the
// relational operator they use, in. Each check returns its own number on a failure.
function has(order: any, key: any) { return key in order; }
function hasLine(lines: number[], index: number) { return index in lines; }
function totals(prices: any) {
    const doubled = prices.map((price) => price * 2);
    return doubled[0] + doubled[1] + doubled[2];
}
function expensive(prices: any) { return prices.filter((price) => price > 3); }
function sum(prices: any) { return prices.reduce((total, price) => total + price, 0); }
export function main() {
    if (!has([1], "length") || has([1], "total")) return 1;
    if (!hasLine([5, 6], 1) || hasLine([5], 4)) return 2;
    const prices = [3, 4, 5];
    if (totals(prices) !== 24) return 4;
    const kept = expensive(prices);
    if (kept.length !== 2 || kept[0] !== 4) return 5;
    if (sum(prices) !== 12) return 6;
    if (!prices.some((price) => price === 5) || prices.every((price) => price > 3)) return 7;
    if (prices.find((price) => price > 3) !== 4 || prices.findIndex((price) => price > 9) !== -1) return 8;
    if (Math.max(1, 9, 3) !== 9 || Math.min(4, 2) !== 2) return 9;
    return 0;
}
