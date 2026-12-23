// Alternate callees with different argument layouts, then reuse both entry points.
function charge(remaining, total) {
    if (remaining === 0) return total;
    return refund(total + 3, remaining - 1, 2);
}

function refund(total, remaining, amount) {
    if (remaining === 0) return total;
    return charge(remaining - 1, total - amount);
}

export function main() {
    return [charge(100000, 5), charge(100001, 5), refund(11, 2, 7)];
}
