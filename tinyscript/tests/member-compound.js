export function main() {
    const row = {n: 2, label: "a"}, values = [3n, 8n];
    let history = 0;
    function receiver() { history = history * 10 + 1; return row; }
    function key() { history = history * 10 + 2; return "n"; }
    function rhs() { history = history * 10 + 3; row.n = 7; return 3; }
    if ((receiver()[key()] **= rhs()) !== 8 || history !== 123 || row.n !== 8) return 1;
    if ((row.label += 4) !== "a4" || row.label !== "a4") return 2;
    if ((values[0] *= (values[1] >>= 1n)) !== 12n || values[1] !== 4n) return 3;

    const inherited = Object.create({count: 9});
    if ((inherited.count -= 2) !== 7 || !Object.hasOwn(inherited, "count")) return 4;
    values.length -= 1;
    if (values.length !== 1) return 5;
    try { values[0] /= 0n; return 6; } catch (e) { if (e.name !== "RangeError" || values[0] !== 12n) return 7; }
    try { values[0] *= 3; return 8; } catch (e) { if (e.name !== "TypeError" || values[0] !== 12n) return 9; }
    const token = Symbol("n");
    row[token] = 15;
    if ((row[token] ^= 6) !== 9 || row[token] !== 9) return 10;
    try { null.n += rhs(); return 11; } catch (e) { if (e.name !== "TypeError" || history !== 123) return 12; }
    try { values.length += -5; return 13; } catch (e) { if (e.name !== "RangeError" || values.length !== 1) return 14; }
    return 0;
}
