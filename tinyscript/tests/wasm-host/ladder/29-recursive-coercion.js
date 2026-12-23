// The recursive edge is implicit: converting a line item invokes its valueOf method.
function invoice(n) {
    if (!n) return 1;
    const valueOf = () => invoice(n - 1);
    const line = { quantity: n, valueOf };
    return +line + 1;
}

export function main() {
    return invoice(1000);
}
