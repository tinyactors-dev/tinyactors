// Direct eval in strict mode: the caller's bindings read and written through their cells, a const write a
// TypeError, a read in a dead zone a ReferenceError, var local to the eval, this the caller's, closures that
// keep the cells; a script's top-level bindings by their names; eval rebound on the global object is called as a value.
function f(a) {
    let b = 2;
    const c = 3;
    const r = [];
    r.push(eval("a + b + c"));
    eval("b = 10");
    r.push(b);
    try { eval("c = 1"); } catch (e) { r.push(e.name); }
    r.push(eval("var local = 5; local"), typeof local);
    r.push(eval("(() => b * 2)()"));
    const g = eval("() => ++b");
    g(); r.push(b);
    r.push(eval("this === undefined"));
    r.push(eval(7));
    r.push(eval("1; if (false) 2;"));
    return r.join("|");
}
console.log(f(1));
const o = { m() { return eval("this === o"); } };
console.log(o.m());
function late() { try { return eval("x"); } catch (e) { return e.name; } let x = 1; }
console.log(late());
let z = 1;
function w() { eval("z = 2"); return z; }
console.log(w(), z);
function outer() { let x = 1; function inner() { x; return eval("x + 1"); } return inner(); }
console.log(outer());
globalThis.eval = (s) => "rebound " + s;
function rebound() { let q = 1; return eval("q"); }
console.log(rebound());
function outer() { let x = 1; const c = 5; function inner() { return eval("x += 1; x + c"); } const r = inner(); return [r, x].join(); }
console.log(outer());
function deep() { let a = 1; return (() => { let b = 2; return function () { let d = 3; return eval("a + b + d"); }; })()(); }
console.log(deep());
function shadow() { let x = 1; function f() { let x = 2; return eval("x"); } return f(); }
console.log(shadow());
function outer() { let x = 1; const inner = () => eval("x"); return inner(); }
console.log(outer());
function outer2() { let x = 1; const inner = function () { return eval("x"); }; return inner(); }
console.log(outer2());
