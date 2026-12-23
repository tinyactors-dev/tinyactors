// Dispatch through closures with distinct captured cells, and resume non-tail callers.
function settlement(rate) {
    let calls = 0;
    return function settle(remaining, total) {
        ++calls;
        if (remaining === 0) return total + calls;
        return settle(remaining - 1, total + rate);
    };
}

function receipt(settle, remaining) {
    const subtotal = settle(remaining, 10);
    return subtotal + 100;
}

function pending(remaining) {
    if (remaining === 0) return 7;
    return remaining + pending(remaining - 1);
}

export function main() {
    const small = settlement(2), large = settlement(5);
    return [receipt(small, 30000), receipt(large, 30000), receipt(small, 2), pending(256)];
}
