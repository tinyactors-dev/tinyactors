// Object literals whose keys are fixed names or strings, built from one layout of the image (one
// shape_literal call), and literals built key by key beside them. Each in a function the tree
// lowering takes.
function make(id, total) { return { id, total, "status": "open", items: [id] }; }
export function main() {
    const a = make(1, 9.5), b = make(2, 3);
    if (a.id !== 1 || a.total !== 9.5 || a.status !== "open" || a.items[0] !== 1) return 1;
    if (Object.keys(b).join(",") !== "id,total,status,items") return 2;
    b.extra = true; delete a.total;
    if (Object.keys(a).join(",") !== "id,status,items" || !b.extra) return 3;
    const big = { a: 1, b: 2, c: 3, d: 4, e: 5, f: 6, g: 7, h: 8 };
    if (big.h !== 8 || JSON.stringify(big) !== '{"a":1,"b":2,"c":3,"d":4,"e":5,"f":6,"g":7,"h":8}') return 4;
    const dup = { x: 1, x: 2 };
    if (dup.x !== 2 || Object.keys(dup).length !== 1) return 5;
    const num = { 1: "one", two: 2 };
    if (num[1] !== "one") return 6;
    let order = "";
    const seq = { first: (order += "a"), second: (order += "b") };
    if (order !== "ab" || seq.second !== "ab") return 7;
    const named = { run: () => 1 };
    if (named.run.name !== "run") return 8;
    const proto = { __proto__: null, k: 1 };
    if (Object.getPrototypeOf(proto) !== null) return 9;
    return 0;
}
