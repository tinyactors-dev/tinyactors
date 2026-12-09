// Async control flow: generators and yield* delegation, for-await over sync and async sources,
// using / await using and the disposable stacks, Promise combinators over thenables, and
// try/catch/finally completions. Each family is the product of its lists; a case logs every step
// (the order of awaits included, which ECMA-262 fixes) and prints the log once at its end, after
// draining the jobs it started, so no output of one case lands in the next.

import { families } from './prng.mjs';

// What every case starts with: the log, and an error's description (SuppressedError and
// AggregateError opened up, a thrown non-error shown as its value). The text of an engine's own
// error is implementation-defined, so only a case's own messages, one word each, are printed.
const HEAD = `const log = [];
const desc = (e) => typeof SuppressedError === "function" && e instanceof SuppressedError ? "S(" + desc(e.error) + "|" + desc(e.suppressed) + ")"
  : e instanceof AggregateError ? "A[" + e.errors.map(desc).join(",") + "]"
  : e instanceof Error ? e.name + (/^[\w-]+$/.test(e.message) ? ":" + e.message : "") : "v:" + show(e, 0);`;

// --- yield* delegation -------------------------------------------------------------------------

// Inner iterables: code defining makeInner(). The custom ones log each method call and its
// argument count (yield* passes exactly one).
const custom = ({ next = 'i < 3 ? { value: i++, done: false } : { value: "end", done: true }', ret = '{ value: "r:" + show(v, 0), done: true }', thr = '{ value: "t:" + show(e, 0), done: false }', async = false } = {}) => `function makeInner() {
  let i = 0;
  const it = {
    [Symbol.${async ? 'asyncIterator' : 'iterator'}]() { log.push("@@iterator"); return this; },
    next(v) { log.push("next(" + show(v, 0) + ")/" + arguments.length); return ${async ? `Promise.resolve(${next})` : next}; },
    ${ret === null ? '' : `return(v) { log.push("return(" + show(v, 0) + ")/" + arguments.length); return ${async ? `Promise.resolve(${ret})` : ret}; },`}
    ${thr === null ? '' : `throw(e) { log.push("throw(" + show(e, 0) + ")/" + arguments.length); return ${async ? `Promise.resolve(${thr})` : thr}; },`}
  };
  return it;
}`;
const INNERS = [
    ['gen', `function* makeInner() {
  try { log.push("i0"); const a = yield 1; log.push("i1:" + show(a, 0)); const b = yield 2; log.push("i2:" + show(b, 0)); return "iret"; }
  catch (e) { log.push("icatch:" + show(e, 0)); yield "recovered"; return "ifromcatch"; }
  finally { log.push("ifinally"); }
}`],
    ['gen-finally-yields', `function* makeInner() {
  try { yield 1; yield 2; } finally { log.push("ifinally"); yield "from-finally"; log.push("ifinally-end"); }
}`],
    ['async-gen', `async function* makeInner() {
  try { await null; const a = yield 1; log.push("i1:" + show(a, 0)); yield Promise.resolve(2); return "iret"; }
  finally { log.push("ifinally"); await null; log.push("ifinally-end"); }
}`],
    ['array', 'function makeInner() { return [1, 2, 3]; }'],
    ['iter-full', custom()],
    ['iter-no-return', custom({ ret: null })],
    ['iter-no-throw', custom({ thr: null })],
    ['iter-return-throws', custom({ ret: '(() => { throw new RangeError("from return"); })()' })],
    ['iter-return-primitive', custom({ ret: '1' })],
    ['iter-next-primitive', custom({ next: 'i++ < 1 ? { value: 0, done: false } : 5' })],
    ['async-iter', custom({ async: true })],
];
const OUTERS = [
    ['sync', false, false], ['sync-catch', false, true], ['async', true, false], ['async-catch', true, true],
];
// Ops on the outer generator: [name, steps], a step being [method, argument], or a loop.
const OPS = [
    ['drain', [['next'], ['next'], ['next'], ['next'], ['next']]],
    ['return-mid', [['next'], ['return', '"R"'], ['next']]],
    ['throw-mid', [['next'], ['throw', '"E"'], ['next'], ['next']]],
    ['return-first', [['return', '"R"'], ['next']]],
    ['throw-first', [['throw', '"E"'], ['next']]],
    ['send', [['next', '"a"'], ['next', '"b"'], ['next', '"c"'], ['next', '"d"']]],
    ['return-twice', [['next'], ['return', '"R1"'], ['return', '"R2"'], ['next']]],
    ['for-break', 'break'],
    ['for-throw', 'throw'],
    ['destructure', 'destructure'],
    ['spread', 'spread'],
];

function delegation([[inner, innerCode], [outer, isAsync, catches], [op, steps]]) {
    const a = isAsync ? 'await ' : '';
    let drive;
    if (Array.isArray(steps)) {
        drive = steps.map(([m, v = '']) => `try { const r = ${a}it.${m}(${v}); log.push("${m} -> " + show(r, 0)); } catch (e) { log.push("${m} threw " + desc(e)); }`).join('\n');
    } else if (steps === 'break' || steps === 'throw') {
        drive = `try { for ${isAsync ? 'await ' : ''}(const v of it) { log.push("got " + show(v, 0)); ${steps === 'break' ? 'break;' : 'throw new TypeError("body");'} } log.push("loop end"); } catch (e) { log.push("loop threw " + desc(e)); }`;
    } else if (steps === 'destructure') {
        drive = isAsync
            ? 'try { let n = 0; for await (const v of it) { log.push("got " + show(v, 0)); if (++n === 2) break; } } catch (e) { log.push("loop threw " + desc(e)); }'
            : 'try { const [x, y] = it; log.push("got " + show(x, 0) + "," + show(y, 0)); } catch (e) { log.push("destructure threw " + desc(e)); }';
    } else {
        drive = `try { log.push("spread " + show(${isAsync ? 'await Array.fromAsync(it)' : '[...it]'}, 0)); } catch (e) { log.push("spread threw " + desc(e)); }`;
    }
    return `${HEAD}
${innerCode}
${isAsync ? 'async function*' : 'function*'} outer() {
  try {
    const r = yield* makeInner();
    log.push("delegate returned " + show(r, 0));
    yield "after";
    return "outer-done";
  }${catches ? ' catch (e) { log.push("outer catch " + desc(e)); return "outer-caught"; }' : ''} finally { log.push("outer finally"); }
}
const it = outer();
${drive}
await ticks(10);
print(log.join(" | "));`;
}

// --- for await ---------------------------------------------------------------------------------

// Sources: code defining source(), with whatever logging shows the protocol's steps.
const SOURCES = [
    ['sync-promises', 'const source = () => [Promise.resolve(1), 2, Promise.resolve(3)];'],
    ['sync-rejecting', `function* source() {
  try { yield 1; yield Promise.reject(new Error("rejected")); yield 3; } finally { log.push("sync finally"); }
}`],
    ['sync-thenables', `function* source() {
  for (let i = 0; i < 3; i++) yield { then(resolve) { log.push("then" + i); resolve("th" + i); } };
}`],
    ['sync-custom', `const source = () => {
  let i = 0;
  return { [Symbol.iterator]() { return this; },
    next() { log.push("snext"); const done = i >= 3; return { value: done ? undefined : Promise.resolve(i++), done }; },
    return(v) { log.push("sreturn/" + arguments.length); return {}; } };
};`],
    ['async-gen', `async function* source() {
  try { for (let i = 0; i < 3; i++) { await null; yield i; } } finally { log.push("async finally"); await null; log.push("async finally end"); }
}`],
    ['async-custom', `const source = () => {
  let i = 0;
  return { [Symbol.asyncIterator]() { return this; },
    next() { log.push("anext"); return Promise.resolve({ value: i, done: i++ >= 3 }); },
    return(v) { log.push("areturn/" + arguments.length); return Promise.resolve({ done: true }); } };
};`],
    ['async-next-rejects', `const source = () => {
  let i = 0;
  return { [Symbol.asyncIterator]() { return this; },
    next() { log.push("anext"); return i++ === 1 ? Promise.reject(new RangeError("next")) : Promise.resolve({ value: i, done: false }); },
    return() { log.push("areturn"); return Promise.resolve({ done: true }); } };
};`],
    ['async-next-primitive', `const source = () => ({ [Symbol.asyncIterator]() { return this; },
  next() { log.push("anext"); return Promise.resolve(5); },
  return() { log.push("areturn"); return {}; } });`],
    ['async-return-rejects', `const source = () => {
  let i = 0;
  return { [Symbol.asyncIterator]() { return this; },
    next() { return Promise.resolve({ value: i, done: i++ >= 4 }); },
    return() { log.push("areturn"); return Promise.reject(new RangeError("return")); } };
};`],
    ['async-return-primitive', `const source = () => {
  let i = 0;
  return { [Symbol.asyncIterator]() { return this; },
    next() { return { value: i, done: i++ >= 4 }; },
    return() { log.push("areturn"); return 1; } };
};`],
    ['return-getter-throws', `const source = () => {
  let i = 0;
  return { [Symbol.iterator]() { return this; },
    next() { return { value: i++, done: i > 4 }; },
    get return() { log.push("get return"); throw new EvalError("getter"); } };
};`],
    ['async-iterator-null', `const source = () => ({
  [Symbol.asyncIterator]: null,
  *[Symbol.iterator]() { try { yield "s0"; yield "s1"; yield "s2"; } finally { log.push("fallback finally"); } } });`],
];
const BODIES = [
    ['all', 'log.push("v " + show(v, 0));'],
    ['break', 'log.push("v " + show(v, 0)); if (++n === 2) break;'],
    ['throw', 'log.push("v " + show(v, 0)); if (++n === 2) throw new TypeError("body");'],
    ['return', 'log.push("v " + show(v, 0)); if (++n === 2) return "returned";'],
    ['continue-outer', 'log.push("v " + show(v, 0)); if (++n === 2) continue outer;'],
    ['destructure-head', null],
];
const TICKERS = [['plain', false], ['ticker', true]];

function forAwait([[source, sourceCode], [body, bodyCode], [, ticker]]) {
    const loop = bodyCode === null
        ? 'for await (const [x] of source()) { log.push("x " + show(x, 0)); }'
        : `for await (const v of source()) { ${bodyCode} }`;
    return `${HEAD}
${sourceCode}
async function run() {
  let n = 0;
  outer: for (let round = 0; round < 1; round++) {
    ${loop}
    log.push("loop end");
  }
  return "fell";
}
${ticker ? 'const ticker = (async () => { for (let i = 0; i < 14; i++) { log.push("t" + i); await null; } })();' : ''}
try { log.push("result " + show(await run(), 0)); } catch (e) { log.push("threw " + desc(e)); }
await ticks(16);
print(log.join(" | "));`;
}

// --- using and the disposable stacks -----------------------------------------------------------

const RESOURCE = `function res(name, kind) {
  switch (kind) {
    case "ok": return { [Symbol.dispose]() { log.push("dispose " + name + "/" + arguments.length); } };
    case "throws": return { [Symbol.dispose]() { log.push("dispose " + name); throw new Error(name); } };
    case "null": return null;
    case "undefined": return undefined;
    case "async-ok": return { async [Symbol.asyncDispose]() { log.push("adispose " + name); await null; log.push("adisposed " + name); } };
    case "async-throws": return { async [Symbol.asyncDispose]() { log.push("adispose " + name); await null; throw new Error(name); } };
    case "sync-returns-rejected": return { [Symbol.dispose]() { log.push("dispose " + name); const p = Promise.reject(new Error(name)); p.catch(() => {}); return p; } };
    case "missing": return {};
    case "getter": return { get [Symbol.dispose]() { log.push("get dispose " + name); return () => log.push("dispose " + name); } };
  }
}`;
const DECLS = ['using', 'await-using', 'stack', 'async-stack'];
const RESOURCE_SETS = [
    ['ok+ok+ok', ['ok', 'ok', 'ok']],
    ['ok+throws+ok', ['ok', 'throws', 'ok']],
    ['throws+throws+throws', ['throws', 'throws', 'throws']],
    ['null+ok+undefined', ['null', 'ok', 'undefined']],
    ['ok+missing+ok', ['ok', 'missing', 'ok']],
    ['async-ok+ok+async-throws', ['async-ok', 'ok', 'async-throws']],
    ['sync-returns-rejected+getter+ok', ['sync-returns-rejected', 'getter', 'ok']],
    ['throws+ok+getter', ['throws', 'ok', 'getter']],
];
const USE_BODIES = [
    ['normal', 'log.push("body");'],
    ['throw', 'log.push("body"); throw new Error("body");'],
    ['return', 'log.push("body"); return "early";'],
    ['break', 'log.push("body"); if (k === 0) break; '],
    ['nested', 'log.push("body"); { DECL inner = res("inner", "throws"); log.push("inner body"); }'],
];

function disposal([decl, [, set], [, bodyCode]]) {
    const async = decl === 'await-using' || decl === 'async-stack';
    const keyword = decl === 'using' || decl === 'stack' ? 'using' : 'await using';
    const declare = (name, kind) => decl === 'using' || decl === 'await-using'
        ? `${keyword} ${name} = res("${name}", "${kind}"); log.push("declared ${name}");`
        : `stack.use(res("${name}", "${kind}")); log.push("used ${name}");`;
    const lines = decl === 'stack' || decl === 'async-stack'
        ? [`${keyword} stack = new ${decl === 'stack' ? 'DisposableStack' : 'AsyncDisposableStack'}();`,
            'stack.defer(() => log.push("deferred"));']
        : [];
    set.forEach((kind, i) => lines.push(declare('r' + i, kind)));
    lines.push(bodyCode.replace('DECL', keyword));
    return `${HEAD}
${RESOURCE}
${async ? 'async ' : ''}function run() {
  for (let k = 0; k < 2; k++) {
    ${lines.join('\n    ')}
    log.push("end of round " + k);
  }
  return "done";
}
try { log.push("result " + show(${async ? 'await ' : ''}run(), 0)); } catch (e) { log.push("threw " + desc(e)); }
await ticks(10);
${decl === 'stack' ? `const s = new DisposableStack(); s.use(res("m", "ok")); const moved = s.move();
log.push("disposed " + s.disposed + " " + moved.disposed);
try { s.use(res("late", "ok")); } catch (e) { log.push("after move " + desc(e)); }
moved.dispose(); moved.dispose(); log.push("disposed twice " + moved.disposed);` : ''}
print(log.join(" | "));`;
}

// --- Promise combinators -----------------------------------------------------------------------

const ELEMENTS = [
    ['value', '1'],
    ['resolved', 'Promise.resolve("r")'],
    ['rejected', 'Promise.reject(new Error("x"))'],
    ['late', '(async () => { await null; await null; return "late"; })()'],
    ['late-reject', '(async () => { await null; throw new Error("late"); })()'],
    ['thenable', '{ then(resolve) { log.push("then"); resolve("th"); } }'],
    ['thenable-throws', '{ then() { log.push("then"); throw new Error("tt"); } }'],
    ['thenable-twice', '{ then(resolve, reject) { resolve("a"); reject(new Error("b")); resolve("c"); } }'],
    ['then-getter-undefined', '{ get then() { log.push("get then"); return undefined; }, k: 1 }'],
    ['then-getter-throws', '{ get then() { log.push("get then"); throw new Error("getter"); } }'],
    ['proxy-promise', '(() => { const t = Promise.resolve("pp"); return new Proxy(t, { get(o, k) { log.push("get " + String(k)); const v = Reflect.get(o, k); return typeof v === "function" ? v.bind(o) : v; } }); })()'],
];
const COMBINATORS = ['all', 'race', 'any', 'allSettled'];

function combinator([[a, aCode], [b, bCode], comb]) {
    return `${HEAD}
const p = Promise.${comb}([${aCode}, ${bCode}]);
p.then((v) => log.push("ok " + show(v, 1)), (e) => log.push("err " + desc(e)));
for (let i = 0; i < 8; i++) { log.push("t" + i); await null; }
print(log.join(" | "));`;
}

// The constructor a combinator runs on and the iterable it reads.
const CONSTRUCTORS = [
    ['Promise', 'const C = Promise;'],
    ['subclass', `class C extends Promise {
  static resolve(v) { log.push("C.resolve " + show(v, 0)); return super.resolve(v); }
  then(f, r) { log.push("C.then"); return super.then(f, r); }
}`],
    ['resolve-not-callable', 'class C extends Promise {} Object.defineProperty(C, "resolve", { value: 1 });'],
    ['custom-executor', `function C(executor) {
  log.push("C()");
  return new Promise((resolve, reject) => executor((v) => { log.push("resolve " + show(v, 1)); resolve(v); }, (e) => { log.push("reject " + desc(e)); reject(e); }));
}
C.resolve = (v) => Promise.resolve(v);`],
    ['not-constructor', 'const C = { resolve: Promise.resolve };'],
];
const ITERABLES = [
    ['array', '[1, Promise.resolve(2)]'],
    ['generator-throws', '(function* () { try { yield 1; throw new SyntaxError("gen"); } finally { log.push("gen finally"); } })()'],
    ['next-primitive', '({ [Symbol.iterator]() { return { next() { return 3; }, return() { log.push("return"); return {}; } }; } })'],
    ['not-iterable', '({})'],
    ['element-then-throws', '({ [Symbol.iterator]() { let i = 0; return { next() { return { value: i++ ? { get then() { throw new Error("then"); } } : 0, done: i > 3 }; }, return() { log.push("return"); return {}; } }; } })'],
];

function constructors([[ctor, ctorCode], [iterable, iterableCode], comb]) {
    return `${HEAD}
${ctorCode}
let p;
try { p = Promise.${comb}.call(C, ${iterableCode}); log.push("returned " + (p instanceof Promise)); } catch (e) { log.push("threw " + desc(e)); }
if (p) Promise.prototype.then.call(p, (v) => log.push("ok " + show(v, 1)), (e) => log.push("err " + desc(e)));
await ticks(10);
print(log.join(" | "));`;
}

// --- try / catch / finally completions ---------------------------------------------------------

const CONTEXTS = ['function', 'generator', 'generator-return', 'async', 'eval'];
const TRIES = [['normal', 'n++;'], ['return', 'return "try";'], ['throw', 'throw "T";'], ['break', 'break;'], ['continue', 'continue outer;']];
const CATCHES = [['none', null], ['normal', 'n++;'], ['return', 'return "catch";'], ['throw', 'throw "C";']];
const FINALLIES = [['normal', 'n++;'], ['return', 'return "finally";'], ['throw', 'throw "F";'], ['break', 'break;'], ['continue', 'continue outer;']];

function completions([context, [, tryCode], [, catchCode], [, finallyCode]]) {
    // Eval code has no return: there a return is an expression statement, whose value is the
    // completion value of the eval.
    const evaluated = context === 'eval';
    const r = (code) => (evaluated ? code.replace(/return ("\w+");/, '$1;') : code);
    const y = context.startsWith('generator') ? 'yield "y";' : context === 'async' ? 'await null;' : '';
    const body = `outer: for (let i = 0; i < 2; i++) {
    log.push("i" + i);
    try { log.push("try"); ${y} ${r(tryCode)} }${catchCode === null ? '' : ` catch (e) { log.push("catch " + show(e, 0)); ${r(catchCode)} }`} finally { log.push("finally"); ${r(finallyCode)} }
    log.push("after");
  }`;
    let run;
    if (evaluated) {
        // The eval code reads only the function's bindings: a direct eval reaching a module's
        // binding (show) is outside Tinyscript's profile, refused, so it names e by String.
        run = `function f() { let n = 0; const log = []; const v = eval(${JSON.stringify(`"start"; ${body.replace('show(e, 0)', 'String(e)')}`)}); return [v, log.join(","), n]; }
try { print(f()); } catch (e) { print("threw " + show(e, 0)); }`;
    } else {
        const head = context === 'async' ? 'async function' : context.startsWith('generator') ? 'function*' : 'function';
        const fn = `${head} f() { let n = 0; const log = []; try { ${body}\n  return ["fell", n]; } finally { print(log.join(",")); } }`;
        if (context === 'function') run = `${fn}\ntry { print(f()); } catch (e) { print("threw " + show(e, 0)); }`;
        else if (context === 'async') run = `${fn}\ntry { print(await f()); } catch (e) { print("threw " + show(e, 0)); }`;
        else {
            const steps = context === 'generator' ? ['next()', 'next()', 'next()', 'next()'] : ['next()', 'return("R")', 'next()'];
            run = `${fn}\nconst g = f();\n${steps.map((s) => `try { print(${JSON.stringify(s)}, g.${s}); } catch (e) { print("threw " + show(e, 0)); }`).join('\n')}`;
        }
    }
    return run;
}

const SUITE = families([
    ['delegation', [INNERS, OUTERS, OPS], delegation],
    ['for-await', [SOURCES, BODIES, TICKERS], forAwait],
    ['disposal', [DECLS, RESOURCE_SETS, USE_BODIES], disposal],
    ['combinator', [ELEMENTS, ELEMENTS, COMBINATORS], combinator],
    ['constructor', [CONSTRUCTORS, ITERABLES, COMBINATORS], constructors],
    ['completion', [CONTEXTS, TRIES, CATCHES, FINALLIES], completions],
]);
export const size = SUITE.size;

const name = (x) => (Array.isArray(x) ? x[0] : String(x));

export function make(index) {
    const { family, tuple, build } = SUITE.at(index);
    return {
        id: `async:${index}`, suite: 'async', lang: 'js', code: build(tuple),
        tags: { family, ...Object.fromEntries(tuple.map((x, i) => ['abcd'[i], name(x)])) },
    };
}

// An oracle without using declarations (Node.js 22) refuses every disposal case's program. Node.js 22
// also predates two changes to async-from-sync iterators that Node.js 26 has: throw on a sync
// iterator with no throw method closes it and rejects with a TypeError (27.1.6.2.3), and a rejected
// value closes the sync iterator (AsyncFromSyncIteratorContinuation's closeOnRejection).
//
// IteratorNext throws a TypeError when a sync iterator's next gives a non-object, and
// %AsyncFromSyncIteratorPrototype%.next rejects with it (27.1.6.2.1, IfAbruptRejectPromise) without
// closing the sync iterator; V8 calls its return first, so a delegating async generator's log has
// one more line.
export const oracleDefects = [{
    probe: '(() => { try { new Function("{ using x = null; }"); return false; } catch { return true; } })()',
    applies: (c) => c.tags.family === 'disposal',
    why: 'has no using declarations',
}, {
    probe: `(async () => {
  const it = { [Symbol.iterator]() { return this; }, next() { return { value: 1, done: false }; }, return() { return {}; } };
  const gen = (async function* () { yield* it; })();
  await gen.next();
  try { await gen.throw("E"); } catch (e) { return e === "E"; }
  return false;
})()`,
    applies: (c) => c.tags.family === 'delegation' && ['array', 'iter-no-throw'].includes(c.tags.a) && c.tags.b.startsWith('async') && c.tags.c.startsWith('throw'),
    why: 'passes throw through a sync iterator with no throw method under yield* (ECMA-262 27.1.6.2.3 closes it and rejects with a TypeError)',
}, {
    probe: `(async () => {
  let closed = false;
  function* source() { try { yield Promise.reject(new Error("x")); } finally { closed = true; } }
  try { for await (const v of source()) {} } catch {}
  return !closed;
})()`,
    applies: (c) => c.tags.family === 'for-await' && c.tags.a === 'sync-rejecting',
    why: 'leaves a sync iterator open when its yielded promise rejects under for await (ECMA-262 27.1.6.4 closes it)',
}, {
    probe: `(async () => {
  let closed = false;
  const it = { [Symbol.iterator]() { return this; }, next() { return 1; }, return() { closed = true; return {}; } };
  try { for await (const x of it) {} } catch {}
  return closed;
})()`,
    applies: (c) => c.tags.family === 'delegation' && c.tags.a === 'iter-next-primitive' && c.tags.b.startsWith('async'),
    why: 'closes a sync iterator whose next gives a non-object under for await and yield* (ECMA-262 27.1.6.2.1 rejects without closing)',
}];
