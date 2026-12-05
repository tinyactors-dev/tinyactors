// yield* from the tree (15.5.5): results pass through, next, throw and return are sent on,
// the done result's value is the yield*'s, and a missing throw method closes and throws.
let log = "";
function* inner(start) { const sent = yield start; yield sent + 1; return 100; }
function* outer() { const result = yield* inner(10); yield result; }
function* cleanup() { try { yield 1; yield 2; } finally { log += "i"; } }
function* wrapper() { try { yield* cleanup(); } finally { log += "o"; } }
function* catching() { try { yield 1; } catch (error) { yield error + 1; } }
function* passes() { const got = yield* catching(); return got; }
function* letters() { yield* "ab"; yield* "cd"; }
function* plain() { yield* "xy"; }
export function main() {
    const g = outer();
    if (g.next().value !== 10) return 1;
    if (g.next(5).value !== 6) return 2;
    if (g.next().value !== 100) return 3;
    if (!g.next().done) return 4;
    const w = wrapper();
    if (w.next().value !== 1) return 5;
    const r = w.return(9);
    if (r.value !== 9 || !r.done || log !== "io") return 6;
    const p = passes();
    if (p.next().value !== 1) return 7;
    if (p.throw(41).value !== 42) return 8;
    let total = 0;
    for (const value of outer()) total += 1;
    if (total !== 3) return 9;
    let text = "";
    for (const value of letters()) text += value;
    if (text !== "abcd") return 10;
    const x = plain();
    x.next();
    let name = "";
    try { x.throw(5); } catch (error) { name = error.name; }
    if (name !== "TypeError" || !x.next().done) return 11;
    return 0;
}
