// Explicit scalar results are contracts; dynamic values of the right tag are returned unboxed.
function sum(a: number, b: any): number { return b === undefined ? a : a + b; }
function both(a: any): boolean { return a; }
function lying(a: any): number { return a; }
export function main() {
    if (later(7) !== 7) return 5;
    if (sum(1, undefined) !== 1) return 1;
    if (sum(1, 2) !== 3) return 2;
    if (both(true) !== true || both(false) !== false) return 3;
    if (lying(4) !== 4) return 4;
    return 0;
}
function later(a: any): number { return a; }
