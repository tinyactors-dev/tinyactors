// The grammar gives undefined its own token, but this binding is mutable.
export function main() {
    let rate = 7;
    let undefined = quantity => rate + quantity;
    function invoice(quantity) { return undefined(quantity); }
    function replace() {
        undefined = quantity => quantity ? 1 + invoice(quantity - 1) : rate;
    }
    replace();
    const total = invoice(64);
    if (total !== 71) throw new Error('stale captured function');
    return total;
}
