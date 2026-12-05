// Regular expression literals in functions the tree lowering takes: a new RegExp object at each
// evaluation, flags, .test and .exec, and updates of captured bindings (count++ in a closure).
function code(text) { return /^[A-Z]{3}-[0-9]+$/.test(text); }
function folded(text) { return /(?:error|closed)/i.test(text); }
function fresh() { const make = () => /a/g; const a = make(), b = make(); a.lastIndex = 2; return a !== b && b.lastIndex === 0; }
function sticky() { const re = /o/g; re.test("foo"); return re.lastIndex; }
function source() { const re = /a\/b+/gi; return re.source + "|" + re.flags + "|" + re.global; }
function counted() { let count = 0, total = 10; const step = () => { count++; --total; return /^y/.test("yes") ? count : -1; }; step(); step(); return count * 100 + total; }
export function main() {
    if (!code("ORD-314") || code("ord-314") || code("ORD-")) return 1;
    if (!folded("Socket CLOSED") || folded("open")) return 2;
    if (!fresh()) return 3;
    if (sticky() !== 2) return 4;
    if (source() !== "a\\/b+|gi|true") return 5;
    if (counted() !== 208) return 6;
    return 0;
}
