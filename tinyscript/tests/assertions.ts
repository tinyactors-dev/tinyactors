type Entry = { n: number };
export function choose(value: number): number;
export function choose(value: string): string;
export function choose(value: any) { return value; }

declare function ambient(p: number): void;

export function main() {
    const row = {n: 9} satisfies Entry;
    const clone = <Entry>row;
    const readonly = [3, 5] as const;
    if (choose(choose(row.n) as number) !== 9 || readonly[1] !== 5) return 1;
    if ((row as any as {n:string})!.n !== 9 || clone !== row) return 2;
    if (choose<number>(7)! !== 7 || !false !== true) return 3;
    let n=1;
    if ((n++ as number) !== 1 || n !== 2) return 4;
    if (1 + 2 as number * 3 !== 9) return 5;
    if (1 === 3 as number - 2 ? false : true) return 6;
    if (false && (n++ satisfies number) || n !== 2) return 7;
    const fake = null as unknown as Entry;
    try { fake!.n; return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    function local(p: unknown): any;
    function local(p: any) { return p; }
    if (local(3 as const) !== 3) return 10;
    let hit = 0;
    row.n
    !false && (++hit === 1);
    if (hit !== 1) return 11;
    if (typeof ambient !== "undefined" || choose<number>(5)!! !== 5) return 12;
    return 0;
}
