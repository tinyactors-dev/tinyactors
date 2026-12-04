// Patterns in catch clauses and for-of heads. Returns 0 when every check holds.
export function main() {
    let caught = 0;
    try { throw { code: 4, detail: [5, 6] }; } catch ({ code, detail: [first, second], missing = 7 }) {
        caught = code + first + second + missing;
    }
    if (caught !== 22) return 1;
    try { throw ["order"]; } catch ([kind]) { if (kind !== "order") return 2; }
    let total = 0;
    for (const [sku, quantity] of [["a", 2], ["b", 3]]) total += sku === "a" ? quantity : quantity * 10;
    if (total !== 32) return 3;
    let shipped = 0;
    for (let { weight, express = false } of [{ weight: 1 }, { weight: 2, express: true }]) shipped += express ? weight * 100 : weight;
    if (shipped !== 201) return 4;
    const readers = [];
    for (const [id] of [[7], [8]]) readers.push(() => id);
    if (readers[0]() !== 7 || readers[1]() !== 8) return 5;
    let letters = "";
    for (const [letter] of ["xy", "z"]) letters += letter;
    if (letters !== "xz") return 6;
    for (var [last] of [[1], [2]]) { }
    if (last !== 2) return 7;
    return 0;
}
