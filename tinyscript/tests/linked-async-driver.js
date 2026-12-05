// A program with no async code of its own: the promise driver of its code compiled at run time drives it.
const p = new Function("return (async () => { await null; return 5; })()")();
console.log(typeof p);
const q = new Function("p", "return p.then(v => console.log(\"then\", v))");
q(p);
