function count(source: any) {
    let n = 0;
    for (const ignored of source) n++;
    return n;
}
function copy(source: any) { return new Map(source); }
export function main() {
    const m = new Map([[0,"zero"], [1,"one"], [2,"two"]]);
    const pairs = m.entries();
    const keys = m.keys();
    const first = pairs.next();
    if (first.done || first.value[0] !== 0 || first.value[1] !== "zero" || keys.next().value !== 0) return 1;
    m.delete(1);
    m.set(0,"changed");
    m.set(1,"last");
    if (pairs.next().value[1] !== "two" || keys.next().value !== 2 || first.value[1] !== "zero") return 2;
    m.clear();
    m.set("new", null);
    if (pairs.next().value[0] !== "new" || keys.next().value !== "new" || !pairs.next().done) return 3;
    m.set("later", 4);
    if (!pairs.next().done || keys.next().value !== "later") return 4;
    const s = new Set([0,1,2,3,4,5,6,7]);
    const values = s.values();
    if (values.next().value !== 0) return 5;
    for (let i = 1; i < 7; i++) s.delete(i);
    s.add(8); s.add(9); s.delete(0); s.add(0);
    if (values.next().value !== 7 || values.next().value !== 8 || values.next().value !== 9 || values.next().value !== 0) return 6;
    if (!values.next().done || values.next().value !== undefined || values.next() === values.next()) return 7;
    const entries = s.entries();
    const p = entries.next().value;
    if (p[0] !== p[1] || !Array.isArray(p)) return 8;
    const a = [,1];
    const it = a.entries();
    const row = it.next().value;
    if (row[0] !== 0 || row[1] !== undefined || row === it.next().value) return 9;
    a.push(2);
    if (it.next().value[1] !== 2 || !it.next().done) return 10;
    a.push(3);
    if (!it.next().done || count(a.keys()) !== 4) return 11;
    const rest = a.values();
    for (const x of rest) break;
    if (rest.next().value !== 1 || count(rest) !== 2) return 12;
    if (count(s) !== 4 || count(m) !== 2 || count("A\uD800\uDC00") !== 2) return 13;
    for (const entry of m) if (entry[0] === "new" && entry[1] !== null) return 14;
    const identity = new Map([[it, first], [first, it]]);
    if (identity.get(first) !== it || !new Set([it]).has(it) || typeof first !== "object") return 15;
    const effects = [];
    a.keys(effects.push("factory")).next(effects.push("next"));
    if (effects.length !== 2 || effects[0] !== "factory") return 16;
    const keySource = m.keys();
    keySource.next();
    if (!new Set(keySource).has("later") || !keySource.next().done) return 17;
    if (copy(null).size || copy(undefined).size || copy(m.entries()).get("later") !== 4) return 18;
    const one = new Set([["key",1]]);
    if (new Map(one).get("key") !== 1 || new Set(m).size !== 2) return 19;
    return 0;
}
