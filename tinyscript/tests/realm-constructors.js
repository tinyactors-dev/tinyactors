// Every built-in constructor of another realm makes that realm's objects (OrdinaryCreateFromConstructor
// with the realm's own intrinsic as the default prototype), as does code the realm runs: a storefront
// whose pricing rules live in a realm of their own must not see its carts, catalogs and receipts
// turn into the checkout's objects. Prints the constructors and values that fail a check, then 0.
import { createRealm } from "tinyscript:compiler";

const g = createRealm().global, h = createRealm().global;
const at = (root, path) => path.split(".").reduce((object, key) => object[key], root);

// Each constructor with arguments that make an instance; null for one checked on its own below.
const constructors = [
  ["Object", []], ["Function", ["sku", "return sku"]], ["Array", [3]], ["Boolean", [true]], ["Number", [42]],
  ["String", ["sku-7"]], ["Date", [0]], ["RegExp", ["sku-[0-9]+", "g"]], ["Promise", [(resolve) => resolve(1)]],
  ["Map", [[["sku-7", 2]]]], ["Set", [["sku-7"]]], ["WeakMap", []], ["WeakSet", []], ["WeakRef", [{}]],
  ["FinalizationRegistry", [() => {}]], ["Error", ["out of stock"]], ["EvalError", ["e"]], ["RangeError", ["e"]],
  ["ReferenceError", ["e"]], ["SyntaxError", ["e"]], ["TypeError", ["e"]], ["URIError", ["e"]],
  ["AggregateError", [[], "e"]], ["SuppressedError", [1, 2, "e"]], ["ArrayBuffer", [8]], ["SharedArrayBuffer", [8]],
  ["Int8Array", [2]], ["Uint8Array", [2]], ["Uint8ClampedArray", [2]], ["Int16Array", [2]], ["Uint16Array", [2]],
  ["Int32Array", [2]], ["Uint32Array", [2]], ["Float16Array", [2]], ["Float32Array", [2]], ["Float64Array", [2]],
  ["BigInt64Array", [2]], ["BigUint64Array", [2]], ["DataView", null], ["DisposableStack", []],
  ["AsyncDisposableStack", []], ["ShadowRealm", []], ["DOMException", ["e"]], ["URL", ["https://shop.example/cart"]],
  ["URLSearchParams", ["sku=7"]], ["Headers", []], ["AbortController", []], ["Request", ["https://shop.example/cart"]],
  ["Response", ["receipt"]], ["Event", ["checkout"]], ["EventTarget", []], ["TextEncoder", []], ["TextDecoder", []],
  ["Intl.Collator", []], ["Intl.DateTimeFormat", []], ["Intl.DisplayNames", ["en", { type: "region" }]],
  ["Intl.DurationFormat", []], ["Intl.ListFormat", []], ["Intl.Locale", ["en"]], ["Intl.NumberFormat", []],
  ["Intl.PluralRules", []], ["Intl.RelativeTimeFormat", []], ["Intl.Segmenter", []],
  ["Temporal.Duration", [1]], ["Temporal.Instant", [0n]], ["Temporal.PlainDate", [2026, 12, 9]],
  ["Temporal.PlainDateTime", [2026, 12, 9]], ["Temporal.PlainMonthDay", [12, 9]], ["Temporal.PlainTime", [9]],
  ["Temporal.PlainYearMonth", [2026, 12]], ["Temporal.ZonedDateTime", [0n, "UTC"]],
];

export function main() {
  const failed = [];
  const expect = (label, check) => {
    try { if (!check()) failed.push(label); } catch (error) { failed.push(`${label} threw ${error}`); }
  };
  const P = Object.getPrototypeOf;
  for (const [name, given] of constructors) {
    const G = at(g, name), H = at(h, name), local = at(globalThis, name);
    const args = name === "DataView" ? [new g.ArrayBuffer(8)] : given;
    expect(`new g.${name}`, () => {
      const made = new G(...args);
      return P(made) === G.prototype && made instanceof G && !(made instanceof local);
    });
    expect(`Reflect.construct(g.${name}, h.${name})`, () => {
      const made = Reflect.construct(G, args, H);
      return P(made) === H.prototype && made instanceof H && !(made instanceof G);
    });
    expect(`Reflect.construct(${name}, g.${name})`, () => P(Reflect.construct(local, args, G)) === G.prototype);
  }
  // Abstract and exotic constructors: Iterator constructs only for a subclass, a Proxy has no prototype of its own.
  expect("Reflect.construct(g.Iterator, h.Iterator)", () => P(Reflect.construct(g.Iterator, [], h.Iterator)) === h.Iterator.prototype);
  expect("new g.Proxy", () => {
    const cart = new g.Proxy(new g.Map(), {}), lines = new g.Proxy(new g.Array(), {});
    return P(cart) === g.Map.prototype && P(lines) === g.Array.prototype && g.Array.isArray(lines) && !("prototype" in g.Proxy);
  });
  // The function constructors the realm's function kinds name, and the objects their functions make.
  const kinds = new g.Function(`return [function* () {}, async function () {}, async function* () {}];`)();
  for (const made of kinds) {
    const Kind = P(made).constructor;
    expect(`${Kind.name} of g`, () => P(P(made)) === g.Function.prototype && Kind !== P(function () {}).constructor &&
      P(new Kind("return 1")) === P(made) && P(Kind) === g.Function);
  }
  // Values the realm's code makes: literals, iterators, results of its built-ins.
  const values = new g.Function(`return {
    object: {}, array: [], function: function () {}, arrow: () => 1, class: class {}, regexp: /sku-[0-9]+/g,
    promise: Promise.resolve(1), async: (async function () {})(), map: new Map(), set: new Set(), weakmap: new WeakMap(),
    weakref: new WeakRef({}), error: new TypeError("e"), date: new Date(0), arguments: (function () { return arguments; })(),
    match: "sku-7".match(/sku/), split: "a,b".split(","), keys: Object.keys({}), template: ((strings) => strings)\`x\`,
    clone: structuredClone(new Map([[1, 2]])), grouped: Map.groupBy([1, 2], (n) => n % 2),
    arrayIterator: [].values(), mapIterator: new Map().keys(), setIterator: new Set().values(),
    stringIterator: ""[Symbol.iterator](), regexpIterator: "sku-7".matchAll(/sku/g), generator: (function* () {})(),
  };`)();
  const own = {
    object: g.Object.prototype, array: g.Array.prototype, function: g.Function.prototype, arrow: g.Function.prototype,
    class: g.Function.prototype, regexp: g.RegExp.prototype, promise: g.Promise.prototype, async: g.Promise.prototype,
    map: g.Map.prototype, set: g.Set.prototype, weakmap: g.WeakMap.prototype, weakref: g.WeakRef.prototype,
    error: g.TypeError.prototype, date: g.Date.prototype, arguments: g.Object.prototype, match: g.Array.prototype,
    split: g.Array.prototype, keys: g.Array.prototype, template: g.Array.prototype, clone: g.Map.prototype,
    grouped: g.Map.prototype,
  };
  for (const key of Object.keys(own)) expect(`g's ${key}`, () => P(values[key]) === own[key]);
  const iterators = new g.Function(`const P = Object.getPrototypeOf;
    return [P([].values()), P(new Map().keys()), P(new Set().values()), P(""[Symbol.iterator]()), P("a".matchAll(/a/g)),
      P(P((function* () {})())), Iterator.prototype];`)();
  const [arrayIterator, mapIterator, setIterator, stringIterator, regexpIterator, generator, iterator] = iterators;
  expect("g's iterators", () => P(values.arrayIterator) === arrayIterator && P(values.mapIterator) === mapIterator &&
    P(values.setIterator) === setIterator && P(values.stringIterator) === stringIterator &&
    P(values.regexpIterator) === regexpIterator && P(P(values.generator)) === generator && P(arrayIterator) === iterator &&
    iterator === g.Iterator.prototype && arrayIterator !== P([].values()) && regexpIterator !== P("a".matchAll(/a/g)));
  // The program's objects stay the program's when the realm's code looks at them.
  const program = { map: new Map(), set: new Set(), weakmap: new WeakMap(), weakset: new WeakSet(), weakref: new WeakRef({}),
    array: [], iterator: [].values(), regexp: /sku/, generator: function* () {} };
  const parents = {};
  for (const key of Object.keys(program)) parents[key] = P(program[key]);
  const seen = new g.Function("values", "parents", "return Object.keys(values).filter((key) => Object.getPrototypeOf(values[key]) !== parents[key])");
  expect(`program's values seen from g`, () => seen(program, parents).length === 0);
  for (const label of failed) console.log(label);
  return 0;
}
