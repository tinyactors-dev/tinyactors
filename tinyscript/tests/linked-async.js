// Async functions and async generators compiled at run time: AsyncFunction, AsyncGeneratorFunction, async
// code in eval and Function bodies, a direct eval's async arrow over its caller's cells, a rejection; the
// same jobs in the same order as Node.
const A = Object.getPrototypeOf(async function () {}).constructor;
const af = new A("x", "const y = await x; return y * 2;");
af(Promise.resolve(21)).then(v => console.log("async", v, af.name, String(af)));
const AG = Object.getPrototypeOf(async function* () {}).constructor;
const ag = new AG("n", "for (let i = 0; i < n; i++) { await null; yield i; }");
(async () => { const out = []; for await (const v of ag(3)) out.push(v); console.log("ag", out.join()); })();
(0, eval)("(async () => { await 1; return 'eval-async'; })()").then(v => console.log(v));
function caller() { let k = 1; return eval("(async () => { await null; k += 10; return k; })()"); }
caller().then(v => console.log("direct", v));
new Function("return Promise.resolve(5).then(v => v + 1)")().then(v => console.log("fn", v));
const failing = new A("throw new TypeError('bad')");
failing().catch(e => console.log("rejected", e.name));
