function id(text: string) { return /^[a-z]+-[0-9]+$/i.test(text); }
function flag(value: any) { return /(?:error|closed)/i.test(value); }
export function main() {
    if (!id("rEQ-017") || id("xx🦋-8") || id("ab-31\n")) return 1;
    if (!flag("🔌Socket CLOSED") || flag("cloſed") || flag("no match")) return 2;
    if (!/\d+$/.test("timeout in 30") || /\d+$/.test("30s")) return 3;
    if (!/^try/.test("trying") || /^try/.test("retry")) return 4;
    if (!/a\$/.test("a$!") || /a\$/.test("a")) return 5;
    if (!/a*/.test("") || !/x|abc/.test("🐜abc") || !/end$/.test("end")) return 6;
    if (!/undefined/.test() || !/42/.test(1427) || /wrong/.test(["ok"])) return 7;
    let count = 0;
    function later() { count++; return "yes"; }
    if (!/^yes$/.test(later(), later()) || count !== 2) return 8;
    return 0;
}
