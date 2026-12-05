// Indirect eval: strict global code compiled at run time. Its value is the completion value; its var is
// its own (strict); this is the global this; return and new.target are SyntaxErrors; arguments is a global name.
const geval = eval;
const r = [];
r.push(geval("1 + 2"));
r.push(geval("var x = 5; x * 2"));
r.push(typeof x);
r.push(geval("1; if (false) 2;"));
r.push(geval("1; if (true) {}"));
r.push(geval("3; while (false) {}"));
r.push(geval("let n = 0; for (let i = 0; i < 3; i++) n += i; n"));
r.push(geval("try { 1 } finally { 2 }"));
r.push(geval("try { 4; throw 0 } catch (e) {}"));
r.push(geval("do { 5; break; } while (true)"));
r.push(geval("switch (1) { case 1: 'one'; }"));
r.push(geval("function f() { return 9 } f()"));
r.push(geval("this === globalThis"));
r.push(geval(42));
r.push(geval(""));
r.push(geval("({a: 1})").a);
r.push((0, eval)("[1,2].length"));
try { geval("return 1"); } catch (e) { r.push(e.name); }
try { geval("new.target"); } catch (e) { r.push(e.name); }
try { geval("1 +"); } catch (e) { r.push(e.name); }
try { geval("nope"); } catch (e) { r.push(e.name); }
r.push(geval("var y = 1; typeof arguments"));
console.log(r.join("|"));
