function identity(value: any) { return value; }

export function main() {
    const pair = Array<number>(1,2);
    const constructed = new Array<{a: number} | null>(null, {a: 4});
    if (pair.length !== 2 || pair[1] !== 2 || constructed[1].a !== 4) return 1;

    const make = Array<number>;
    const id = identity<Array<{x:number}>>;
    if (make(1,2,3).length !== 3 || id(7) !== 7) return 2;

    const box = { f(x) { return x; } };
    if (box.f<{a: string, b: number}>(9) !== 9) return 3;
    const table = new Map<string, number>();
    table.set("x", 5);
    if (table.get("x") !== 5) return 4;
    if ((3 < 4) !== true || (6 > 7) !== false || 5 < 3 > 2) return 5;
    const arr = [99], threshold = 1, key = "x";
    if (arr < threshold > [0] || arr < threshold > /* numeric */ .5) return 6;
    if (!(key<number> in {x: 1})) return 7;
    return 0;
}
