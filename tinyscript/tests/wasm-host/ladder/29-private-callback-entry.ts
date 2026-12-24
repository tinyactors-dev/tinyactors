// A guarded typed call needs quote's table identity, not a callback capability.
// The other addressed function really is passed to a native callback operation.
function quote(total: number): number { return Math.abs(total) + 2; }
function accepted() { return 17; }
export function main() {
    const order = { total: -7 };
    return [quote(order.total), [0].map(accepted)[0]];
}
