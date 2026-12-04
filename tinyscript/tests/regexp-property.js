// Unicode property escapes in a support desk's ticket triage: names in any script, emoji in a
// subject, and which scripts a customer wrote in. Literals compile with the image; the RegExp
// constructor compiles at run time. 0 when every check holds, else the first that failed.

function scripts(text) {
    const found = [];
    for (const name of ["Latin", "Greek", "Cyrillic", "Han", "Arabic"])
        if (new RegExp("\\p{Script=" + name + "}", "u").test(text)) found.push(name);
    return found.join(",");
}

export function main() {
    const customer = "Zoë Ångström";
    if (!/^[\p{L}\p{M} ]+$/u.test(customer)) return 1;
    if (/^\p{Lu}/u.test("ömer") || !/^\p{Lu}/u.test("Ömer")) return 2;
    if ("Order 42 ✅ shipped 🚚".match(/\p{Extended_Pictographic}/gu).length !== 2) return 3;
    if (scripts("Привет, Ζωή, 王") !== "Greek,Cyrillic,Han" || scripts("Zoë") !== "Latin") return 4;
    if ("a1٣߂".replace(/\p{Nd}/gu, "#") !== "a###") return 5;
    if (!/\p{scx=Arab}/u.test("،") || /\p{sc=Arab}/u.test("،")) return 6;
    if (/\P{Any}/u.test("x") || !/[\P{ASCII}]/u.test("é") || /\p{ASCII}/u.test("é")) return 7;
    if (!/\p{gc=Cased_Letter}/u.test("x") || !/\p{General_Category=Decimal_Number}/u.test("7")) return 8;
    if (!/^\p{Lowercase_Letter}$/ui.test("A") || !/^[\p{Lu}--[A-Z]]$/v.test("Ö") || /^[\p{Lu}--[A-Z]]$/v.test("Q")) return 9;
    for (const bad of ["\\p{Lu", "\\p{Script}", "\\p{gc=Latin}", "\\p{Block=Basic_Latin}", "\\p{lu}", "\\P{Basic_Emoji}"]) {
        let threw = false;
        try { new RegExp(bad, "v"); } catch (error) { threw = error instanceof SyntaxError; }
        if (!threw) return 11;
    }
    if (!/\p{Lu}/.test("p{Lu}")) return 12; // Without u, \p is an identity escape.
    if (!new RegExp("^\\p{Script_Extensions=Latin}+$", "u").test("Zoë")) return 13;
    return 0;
}
