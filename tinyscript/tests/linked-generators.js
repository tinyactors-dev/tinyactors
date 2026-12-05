// Generators compiled at run time: GeneratorFunction, generators in Function and eval code, a direct eval's
// generator over its caller's cells, return and throw through finally and catch, and a program generator
// resumed from code compiled at run time and the reverse.
const G = Object.getPrototypeOf(function* () {}).constructor;
const g = G("a", "yield a; const b = yield a + 1; return b * 2;");
const it = g(5);
console.log(JSON.stringify(it.next()), JSON.stringify(it.next()), JSON.stringify(it.next(10)), JSON.stringify(it.next()));
console.log([...G("yield* [1, 2, 3]")()].join(), String(g), Object.getPrototypeOf(g) === G.prototype);
const f = new Function("return function* (n) { for (let i = 0; i < n; i++) yield i * i; }");
console.log([...f()(4)].join());
console.log((0, eval)("function* h() { yield 'x'; yield 'y'; } [...h()].join('')"));
function caller() { let k = 3; return [...eval("(function* () { yield k; k++; yield k; })()")].join() + " " + k; }
console.log(caller());
const t = G("try { yield 1; } finally { yield 'cleanup'; }")();
console.log(JSON.stringify(t.next()), JSON.stringify(t.return(9)), JSON.stringify(t.next()), JSON.stringify(t.next()));
const th = G("try { yield 1; } catch (e) { yield 'caught ' + e; }")();
th.next(); console.log(JSON.stringify(th.throw('boom')));
function* p() { yield 1; yield 2; }
const pit = p();
console.log((0, eval)("pit.next().value + pit.next().value"));
const q = (0, eval)("(function* () { yield* p(); })()");
console.log([...q].join());
