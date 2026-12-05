// TypeScript's optional parameters: the ? and the annotation erase, and a missing argument is undefined.
function total(price: number, discount?: number): number { return discount === undefined ? price : 10; }
function withShipping(price: number, shipping?: number) { return shipping === undefined ? price : price + shipping; }

export function main() {
    if (total(1, 2) !== 10 || total(1, undefined) !== 1) return 1;
    if (withShipping(1, 2) !== 3 || withShipping(3, undefined) !== 3 || withShipping(4) !== 4) return 2;
    return 0;
}
