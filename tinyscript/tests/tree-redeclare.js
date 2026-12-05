// A var, a function declaration or both may name one variable more than once in a function
// (ECMA-262 8.2.1 VarDeclaredNames, 14.3.2.1): every declaration names the same variable, a var
// declared again keeps its value, and the last function declaration of a name wins.
function counts() {
    var a = 1; var a = a + 1;
    for (var i = 0; i < 2; i++) {} for (var i = 0; i < 3; i++) {}
    var h; if (a > 1) { var h = 10; } else { var h = 20; }
    var kept = 4; var kept;
    return [a, i, h, kept].join(",");
}
function captured() {
    var c = 0; var c = 5;
    var read = function () { return c; };
    var c = c + 1;
    return read();
}
function functions() {
    var k; function k() { return 7; }
    function m() { return 1; } function m() { return 2; }
    return typeof k + "," + k() + "," + m();
}
export function main() {
    if (counts() !== "2,3,10,4") return 1;
    if (captured() !== 6) return 2;
    if (functions() !== "function,7,2") return 3;
    return 0;
}
