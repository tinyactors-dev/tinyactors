// Statements lowered from the tree through the IR (src/lower-tree-statement.c): every function above
// main uses only what the lowering from the tree covers, so it moves over; main, which the token
// compiler lowers, checks them. lab is a label on an if and exits leaves one finally six ways,
// which the token compiler refuses.
function sign(x) { if (x > 0) return 1; else if (x < 0) return 2; return 0; }
function nest(a, b) { if (a > 0) { if (b > 0) { return "pp"; } return "p"; } else { return "n"; } }
function lab(a) { L: if (a > 0) { if (a > 5) break L; return "small"; } return "big or none"; }
function pick(x) { switch (x) { case 1: return "one"; case 2: case 3: return "two or three"; case "s": return "string"; default: return "other"; } }
function sw2(x) { switch (x) { case 1: { break; } default: return "d"; } return "broke"; }
function thrower(x) { if (x > 1) throw "big"; return x; }
function caught(x) { try { if (x > 1) throw "big"; return "fine"; } catch (e) { return "caught " + e; } }
function fin(x) { try { if (x > 1) throw "big"; return "fine"; } finally { thrower(0); } }
function over() { try { return "try"; } finally { return "finally"; } }
function wh(x) { while (x < 10) { if (x > 3) return x; return 99; } return 0; }
function loopy(x) { while (x > 0) { if (x > 3) break; return "in"; } return "out"; }
function silent() { ; debugger; return 7; }
function hoisted() { return v; var v; }
function hv() { var w = 5; return w; }
function exits(n) {
    L1: { L2: { L3: { L4: { L5: {
        try { if (n === 1) break L1; if (n === 2) break L2; if (n === 3) break L3; if (n === 4) break L4; if (n === 5) break L5; return "none"; }
        finally { thrower(0); }
    } return 5; } return 4; } return 3; } return 2; } return 1;
}
function ofor(n) { for (;;) { if (n > 2) return "big"; return "small"; } }
export function main() {
    if (sign(5) !== 1 || sign(-3) !== 2 || sign(0) !== 0) return 1;
    if (nest(1, 1) !== "pp" || nest(1, 0) !== "p" || nest(0, 0) !== "n") return 2;
    if (lab(0) !== "big or none" || lab(3) !== "small" || lab(9) !== "big or none") return 3;
    if (pick(1) !== "one" || pick(3) !== "two or three" || pick("s") !== "string" || pick(9) !== "other") return 4;
    if (sw2(1) !== "broke" || sw2(2) !== "d") return 5;
    let threw = "";
    try { thrower(5); } catch (e) { threw = e; }
    if (threw !== "big" || thrower(1) !== 1) return 6;
    if (caught(0) !== "fine" || caught(2) !== "caught big") return 7;
    let f = ""; try { fin(5); } catch (e) { f = e; }
    if (f !== "big" || fin(0) !== "fine") return 8;
    if (over() !== "finally") return 9;
    if (wh(5) !== 5 || wh(1) !== 99 || wh(20) !== 0) return 10;
    if (loopy(5) !== "out" || loopy(1) !== "in" || loopy(0) !== "out") return 11;
    if (silent() !== 7) return 12;
    if (hoisted() !== undefined || hv() !== 5) return 13;
    if (ofor(3) !== "big" || ofor(1) !== "small") return 14;
    if (exits(1) !== 1 || exits(2) !== 2 || exits(3) !== 3 || exits(4) !== 4 || exits(5) !== 5 || exits(6) !== "none") return 15;
    return 0;
}
