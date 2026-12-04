function emptySet() { return new Set(); }

export function main() {
    const set = emptySet();
    const other = new Set();
    const alias = set.add(set).add(other);
    if (alias !== set || set === other || !set.has(set) || set.has(new Set())) { return 1; }
    set.clear();
    set.add(1).add(1n).add(true).add("1").add(null).add();
    if (set.size !== 6 || !set.has(undefined)) { return 2; }
    set.add(0 / 0).add(0 / 0).add(-0).add(0);
    if (set.size !== 8 || !set.delete(0 / 0) || !set.has(-0)) { return 3; }
    set.add("ab" + "cd").add("abcd").add("xy".charAt(0)).add("x");
    set.add("\uD800").add("\uD800".charAt(0));
    if (set.size !== 10 || !set.has("a" + "bcd")) { return 4; }
    set.add(18446744073709551616n).add(18446744073709551615n + 1n);
    set.add(-18446744073709551616n);
    if (set.size !== 12 || !set.has(-18446744073709551616n)) { return 5; }
    set.add("first", other.add(42));
    if (!other.has(42) || set.has(42)) { return 6; }
    if (set.clear() !== undefined || set.size !== 0 || set.delete(null)) { return 7; }
    for (let i = 0; i < 128; i++) { set.add(i); }
    for (let i = 0; i < 120; i++) { set.delete(i); }
    for (let i = 128; i < 256; i++) { set.add(i); }
    if (set.size !== 136 || set.has(119) || !set.has(120) || !set.has(255)) { return 8; }
    if (!set || (set || other) !== set || (set && other) !== other) { return 9; }
    const letters = new Set("aba\u{1f41c}\uD83D\uDC1C\uD800a\uDFFF");
    if (letters.size !== 5 || !letters.has("🐜") || !letters.has("\uD800") || !letters.has("\uDFFF")) { return 10; }
    letters.delete("a");
    letters.add(letters);
    const copy = new Set(letters, letters.add("later"));
    letters.clear();
    if (copy.size !== 6 || !copy.has(letters) || copy.has(copy) || !copy.has("later")) { return 11; }
    if (new Set(null).size !== 0 || new Set(undefined).size !== 0 || new Set("").size !== 0) { return 12; }
    return 0;
}
