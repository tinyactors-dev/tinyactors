// Template literals and the undefined keyword, each in a function the tree lowering takes.
function empty() { return ``; }
function plain() { return `orders`; }
function one(n) { return `${n}`; }
function around(n) { return `total: ${n} EUR`; }
function two(a, b) { return `${a}${b}`; }
function escapes() { return `a\tb\n\u0041\u{1F600}\x41\`\${}$`; }
function dollars(n) { return `$${n}$ {}$`; }
function nested(n) { return `outer ${`inner ${n}`} done`; }
function kinds(n, s, b) { return `${n},${s},${b},${null},${undefined}`; }
function commas(n) { let c = 0; return `${(c = n, c + 1)}:${c}`; }
function order() { let log = ""; let r = `${(log += "a", log)}-${(log += "b", log)}`; return r + "|" + log; }
function lines() { return `first
second`; }
function nothing() { return undefined; }

export function main() {
    if (empty() !== "" || empty().length !== 0) return 1;
    if (plain() !== "orders") return 2;
    if (one(3) !== "3" || one(-0) !== "0") return 3;
    if (around(12.5) !== "total: 12.5 EUR") return 4;
    if (two("pay", 7) !== "pay7") return 5;
    if (escapes() !== "a\tb\nA\u{1F600}A`${}$") return 6;
    if (dollars(1) !== "$1$ {}$") return 7;
    if (nested(2) !== "outer inner 2 done") return 8;
    if (kinds(1, "s", true) !== "1,s,true,null,undefined") return 9;
    if (commas(4) !== "5:4") return 10;
    if (order() !== "a-ab|ab") return 11;
    if (lines() !== "first\nsecond") return 12;
    if (nothing() !== undefined) return 13;
    return 0;
}
