function make(value: any) { return Array(value); }
function brand(value: any) { return Array.isArray(value); }

export function main() {
    const a = new Array(3);
    if (a.length !== 3 || 0 in a || a.pop() !== undefined || a.length !== 2) return 1;
    if (a.push("x", a.length) !== 4 || a[2] !== "x" || a[3] !== 2) return 2;
    if (a.push(a.pop(), a.push(true), a.length) !== 7) return 3;
    if (a[3] !== true || a[4] !== 2 || a[5] !== 4 || a[6] !== 4) return 4;
    if (a.pop(a.push(17)) !== 17 || a.length !== 7) return 5;
    const b = Array.of(3);
    if (b.length !== 1 || b.pop() !== 3 || b.pop() !== undefined || b.push() !== 0) return 6;
    if (Array.of(1n, undefined, b,)[2] !== b || Array(2, 3,).length !== 2) return 7;
    if (make(4).length !== 4 || make("4")[0] !== "4" || make(undefined).length !== 1 || make(a)[0] !== a) return 8;
    if (!brand(a) || brand(new Map()) || brand("") || brand(null) || Array.isArray()) return 9;
    if (Array.isArray(7, b.push(5)) || b.length !== 1 || Array.isArray(a.pop()) || a.length !== 6) return 10;
    const empty = new Array;
    if (empty.length !== 0 || !Array.isArray(Array.of()) || Array().length !== 0) return 11;
    const ignored = 7 ?? a.push(1,2,3,4,5);
    if (ignored !== 7 || a.push(8,9,10) !== 9 || a[8] !== 10) return 12;
    const sparse = Array(4294967295);
    if (sparse.pop() !== undefined || sparse.push("last") !== 4294967295 || sparse.pop() !== "last") return 13;
    return 0;
}
