// Finite tail calls must not consume the host's call stack or lose accumulator arguments.
function orderTotal(remaining, total) {
    if (remaining === 0) return total;
    return orderTotal(remaining - 1, total + remaining);
}

export function main() {
    return [orderTotal(100000, 7), orderTotal(0, 19), orderTotal(3, 11)];
}
