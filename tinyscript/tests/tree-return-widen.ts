// A function annotated number or boolean that returns a tagged value is lowered with a dynamic
// result: the value comes back as JavaScript gives it, even where the annotation does not hold.
function sum(a: number, b: any): number { return b === undefined ? a : a + b; }
function both(a: any): boolean { return a; }
function lying(a: any): number { return a; }
export function main() {
    if (later(undefined) !== undefined) return 5;
    if (sum(1, undefined) !== 1) return 1;
    if (sum(1, 2) !== 3) return 2;
    if (both(true) !== true || both(false) !== false) return 3;
    if (lying(undefined) !== undefined) return 4;
    return 0;
}
function later(a: any): number { return a; }
