// TypeScript's heritage erases: extends N<T> evaluates N, implements is a type; and an optional
// parameter (v?: T) of a method, a constructor or a closure takes undefined when it is missing.
interface Labelled { label?: string }
class Entry<T> {
    value?: T;
    constructor(value?: T) { this.value = value; }
    describe(prefix?: string): string { return (prefix ?? "entry") + ":" + String(this.value); }
}
class Count extends Entry<number> implements Labelled {
    label?: string;
}
const Text = class extends Entry<string> {
    constructor(value?: string | null) { super(value ?? "blank"); }
};
const fallback = (value?: number): number => value ?? 7;
export function main(): number {
    if (new Count(3).describe() !== "entry:3" || new Count(4).describe("count") !== "count:4") return 1;
    if (!(new Count() instanceof Entry) || new Count().value !== undefined) return 2;
    if (new Text("note").value !== "note" || new Text(null).value !== "blank" || new Text().value !== "blank") return 3;
    if (fallback() !== 7 || fallback(2) !== 2) return 4;
    return 0;
}
