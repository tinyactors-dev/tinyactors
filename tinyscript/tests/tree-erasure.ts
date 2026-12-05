// TypeScript's assertions erase to their operands: x as T, x satisfies T, x as const, x! and <T>x,
// type parameters and type arguments, f<T>(x) and o.get<T>(x), each in a function the tree lowering takes; <T>x also reads a captured binding through a closure.
interface Order { total: number; note?: { text: string } }
function total(o) { return (o as Order).total + (o satisfies Order).total; }
function note(o) { return o.note!.text; }
function cast(x) { return <number>x + 1; }
function constant() { const k = "pay" as const; return k; }
function method(s) { return s!.toUpperCase!(); }
function same<T>(x: T): T { return x; }
function doubled(o) { return o.get<number>(2) + o?.get<number>(1); }
function captured(amount) { const add = (n) => <number>amount + n; return add(1); }
export function main() {
    const o = {total: 2, note: {text: "gift"}};
    if (total(o) !== 4) return 1;
    if (note(o) !== "gift") return 2;
    if (cast(4) !== 5) return 3;
    if (constant() !== "pay") return 4;
    if (method("ab") !== "AB") return 5;
    if (captured(41) !== 42) return 6;
    if (same<number>(3) !== 3) return 7;
    if (doubled({get: (n) => n * 2}) !== 6) return 8;
    return 0;
}
