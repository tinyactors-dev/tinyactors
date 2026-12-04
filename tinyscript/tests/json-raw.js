export function main() {
    const raw = JSON.rawJSON("12345678901234567890");
    if (!JSON.isRawJSON(raw) || raw.rawJSON !== "12345678901234567890") return 1;
    if (Object.getPrototypeOf(raw) !== null || !Object.isFrozen(raw) || Object.keys(raw).join() !== "rawJSON") return 2;
    if (JSON.stringify({big: raw, list: [JSON.rawJSON("true"), JSON.rawJSON('"x"')]}) !== '{"big":12345678901234567890,"list":[true,"x"]}') return 3;
    if (JSON.stringify(raw) !== "12345678901234567890" || JSON.stringify(JSON.rawJSON(null)) !== "null") return 4;
    if (JSON.isRawJSON({rawJSON: "1"}) || JSON.isRawJSON(Object.freeze(Object.create(null))) || JSON.isRawJSON(1)) return 5;
    for (const bad of ["", " 1", "1\n", "{}", "[]", "nope", "1 2"]) {
        try { JSON.rawJSON(bad); return 6; } catch (e) { if (e.name !== "SyntaxError") return 7; }
    }
    try { JSON.rawJSON(Symbol()); return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    if (JSON.rawJSON(7).rawJSON !== "7" || JSON.rawJSON.length !== 1 || JSON.isRawJSON.name !== "isRawJSON") return 10;
    return 0;
}
