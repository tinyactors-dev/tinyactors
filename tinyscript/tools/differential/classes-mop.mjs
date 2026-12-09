// Classes and the meta-object protocol: a derived constructor whose super() gives back another
// object, private names reached through subclasses, Proxies and stamped objects, the order in which
// computed keys, field initializers and static blocks run, super property access against getters,
// setters and Proxies on the home object's prototype, and parameter lists whose defaults close over
// earlier parameters, hit their temporal dead zone or run a direct eval. Each family is the product
// of its lists; a case prints its log.

import { families } from './prng.mjs';

// An error as its name only: the text of an engine's own message is implementation-defined.
const HEAD = `const log = [];
const err = (e) => (e instanceof Error ? e.name : "v:" + show(e, 0));
const attempt = (label, f) => { try { log.push(label + "=" + show(f(), 0)); } catch (e) { log.push(label + "!" + err(e)); } };`;

// --- super() returning another object --------------------------------------------------------

const BASE_RETURNS = [
    ['nothing', ''],
    ['object', 'return { from: \"base\" };'],
    ['proxy', 'return new Proxy({ from: \"proxy\" }, { defineProperty(t, k, d) { log.push(\"define \" + String(k)); return Reflect.defineProperty(t, k, d); }, get(t, k, r) { if (typeof k === \"string\") log.push(\"get \" + k); return Reflect.get(t, k, r); } });'],
    ['primitive', 'return 7;'],
    ['null', 'return null;'],
    ['function', 'return function stamped() {};'],
    ['frozen', 'return Object.freeze({ from: \"frozen\" });'],
    ['non-extensible', 'return Object.preventExtensions({ from: \"sealed\" });'],
];
const DERIVED_BODIES = [
    ['plain', 'super(); log.push(\"after super\");'],
    ['return-this', 'super(); return this;'],
    ['return-object', 'super(); return { other: 1 };'],
    ['return-primitive', 'super(); return 1;'],
    ['return-undefined-no-super', 'return undefined;'],
    ['no-super', 'log.push(\"no super\");'],
    ['super-twice', 'super(); try { super(); } catch (e) { log.push(\"second \" + err(e)); }'],
    ['arrow-super', 'const go = () => super(); go(); log.push(\"arrow ok \" + (this !== undefined));'],
    ['this-before-super', 'try { this.early = 1; } catch (e) { log.push(\"early \" + err(e)); } super();'],
];
const DERIVED_FIELDS = [
    ['none', ''],
    ['public', 'tag = (log.push(\"init tag\"), \"t\");'],
    ['private', '#secret = (log.push(\"init secret\"), 42); static peek(o) { return #secret in o ? o.#secret : \"no brand\"; }'],
    ['private-method', '#m() { return \"m\"; } static peek(o) { try { return o.#m(); } catch (e) { return \"call \" + err(e); } }'],
];

function superReturn([[, baseCode], [, bodyCode], [fields, fieldCode]]) {
    return `${HEAD}
class Base { constructor() { log.push(\"base\"); ${baseCode} } }
class Derived extends Base {
  ${fieldCode}
  constructor() { ${bodyCode} }
}
let made;
try { made = new Derived(); log.push(\"made \" + typeof made); } catch (e) { log.push(\"new \" + err(e)); }
if (made !== undefined) {
  attempt(\"instanceof\", () => made instanceof Derived);
  attempt(\"keys\", () => Object.keys(made));
  ${fields === 'public' ? 'attempt("tag", () => made.tag);' : ''}
  ${fields === 'private' || fields === 'private-method' ? 'attempt("peek", () => Derived.peek(made)); attempt("twice", () => { Derived.peek(new Derived()); return "ok"; });' : ''}
  attempt(\"proto\", () => Object.getPrototypeOf(made) === Derived.prototype);
}
print(log.join(\" | \"));`;
}

// --- private names through other receivers ----------------------------------------------------

const PRIVATES = [
    ['field', '#p = 1;', 'o.#p', 'o.#p = 5', 'o.#p += 2'],
    ['method', '#p() { return \"m\"; }', 'o.#p()', 'o.#p = 5', 'o.#p += 2'],
    ['getter', 'get #p() { return \"g\"; }', 'o.#p', 'o.#p = 5', 'o.#p += 2'],
    ['setter', 'set #p(v) { log.push(\"set \" + v); }', 'o.#p', 'o.#p = 5', 'o.#p += 2'],
    ['accessor-pair', 'get #p() { return this.v ?? 0; } set #p(v) { this.v = v; }', 'o.#p', 'o.#p = 5', 'o.#p += 2'],
    ['static-field', 'static #p = 1;', 'o.#p', 'o.#p = 5', 'o.#p += 2'],
    ['static-method', 'static #p() { return \"sm\"; }', 'o.#p()', 'o.#p = 5', 'o.#p += 2'],
];
// Receivers: expressions of K (the class) and S (a subclass).
const RECEIVERS = [
    ['instance', 'new K()'],
    ['subclass-instance', 'new S()'],
    ['class', 'K'],
    ['subclass', 'S'],
    ['proxy', 'new Proxy(new K(), {})'],
    ['created', 'Object.create(new K())'],
    ['stamped', 'new Stamp({ plain: 1 })'],
    ['frozen-stamped', 'new Stamp(Object.freeze({}))'],
    ['other-class', 'new (class Other { #p = 1; })()'],
    ['primitive', '1'],
];
const OPERATIONS = [['read', 2], ['write', 3], ['compound', 4], ['in', null], ['destructure', null], ['optional', null]];

function privates([[kind, member, read, write, compound], [receiver, receiverCode], [operation, at]]) {
    const isStatic = kind.startsWith('static');
    const expression = at === 2 ? read : at === 3 ? write : at === 4 ? compound
        : operation === 'in' ? '#p in o'
        : operation === 'destructure' ? `(({ v: ${isStatic || kind === 'method' || kind === 'getter' ? 'o.v' : 'o.#p'} } = { v: 9 }), ${kind === 'method' || kind === 'static-method' ? 'typeof o.#p' : 'o.#p'})`
        : `o?.#p${kind.endsWith('method') ? '()' : ''}`;
    // A stamp: a class whose base returns the given object, so its private field is added to it.
    return `${HEAD}
class Ret { constructor(o) { return o; } }
class K { ${member} static run(o) { return ${expression}; } }
class S extends K {}
class Stamp extends Ret { #p = \"stamped\"; static run(o) { return o.#p; } }
let o;
try { o = ${receiverCode}; } catch (e) { log.push(\"receiver \" + err(e)); }
attempt(\"${operation}\", () => K.run(o));
attempt(\"again\", () => K.run(o));
${receiver.includes('stamped') ? 'attempt("stamp", () => Stamp.run(o));' : ''}
attempt(\"own\", () => Reflect.ownKeys(o ?? {}).map(String));
print(log.join(\" | \"));`;
}

// --- evaluation order of computed keys, fields and static blocks ------------------------------

// Key expressions: logged, then the key a ToPropertyKey of them gives.
const KEYS = [
    ['string', '(log.push(\"key N\"), \"kN\")'],
    ['to-primitive', '(log.push(\"key N\"), { [Symbol.toPrimitive](h) { log.push(\"toPrimitive N \" + h); return \"kN\"; } })'],
    ['to-string', '(log.push(\"key N\"), { toString() { log.push(\"toString N\"); return \"kN\"; }, valueOf() { log.push(\"valueOf N\"); return 0; } })'],
    ['symbol', '(log.push(\"key N\"), Symbol.for(\"kN\"))'],
    ['number', '(log.push(\"key N\"), 1.50)'],
    ['throws', '(log.push(\"key N\"), { [Symbol.toPrimitive]() { log.push(\"toPrimitive N\"); throw new RangeError(\"key\"); } })'],
];
// Members: a function of the key expression and its number.
const MEMBERS = [
    ['method', (k, n) => `[${k}]() { return \"method ${n}\"; }`],
    ['static-method', (k, n) => `static [${k}]() { return \"static method ${n}\"; }`],
    ['field', (k, n) => `[${k}] = (log.push(\"init ${n}\"), \"field ${n}\");`],
    ['static-field', (k, n) => `static [${k}] = (log.push(\"static init ${n}\"), \"static ${n}\");`],
    ['getter', (k, n) => `get [${k}]() { return \"getter ${n}\"; }`],
    ['static-block', (k, n) => `static { log.push(\"block ${n} \" + String(${k})); }`],
    ['private-field', (k, n) => `#f${n} = (log.push(\"private init ${n}\"), String(${k}));`],
];

function keyOrder([[, key], [, first], [, second], [, third]]) {
    const members = [first, second, third].map((m, i) => m(key.replaceAll('N', String(i)), i));
    return `${HEAD}
let C;
try {
  C = class { constructor() { log.push(\"ctor\"); } ${members.join('\n  ')} };
  log.push(\"defined\");
} catch (e) { log.push(\"define \" + err(e)); }
if (C) {
  attempt(\"static\", () => Reflect.ownKeys(C).filter((k) => typeof k !== \"string\" || ![\"length\", \"name\", \"prototype\"].includes(k)).map(String));
  attempt(\"proto\", () => Reflect.ownKeys(C.prototype).map(String));
  attempt(\"instance\", () => { const o = new C(); return Reflect.ownKeys(o).map((k) => String(k) + \":\" + show(o[k], 0)); });
}
print(log.join(\" | \"));`;
}

// --- super property access --------------------------------------------------------------------

// What the home object's prototype is: an expression, with `log` for its traps and accessors.
const SUPER_PROTOS = [
    ['data', '({ x: \"proto x\", m() { return \"proto m \" + (this === self); } })'],
    ['accessor', '({ get x() { log.push(\"get x\"); return \"getter \" + (this === self); }, set x(v) { log.push(\"set x \" + v + \" \" + (this === self)); }, m() { return \"m\"; } })'],
    ['getter-only', '({ get x() { return \"only getter\"; } })'],
    ['read-only', 'Object.defineProperty({}, \"x\", { value: \"fixed\", writable: false, configurable: true })'],
    ['proxy', 'new Proxy({ x: \"px\" }, { get(t, k, r) { log.push(\"trap get \" + String(k) + \" \" + (r === self)); return Reflect.get(t, k, r); }, set(t, k, v, r) { log.push(\"trap set \" + String(k) + \" \" + (r === self)); return Reflect.set(t, k, v, r); } })'],
    ['null', 'null'],
];
const SUPER_OPS = [
    ['read', 'super.x'],
    ['computed', 'super[key()]'],
    ['write', '(super.x = \"w\", [self.x, Object.hasOwn(self, \"x\")])'],
    ['compound', '(super.x += \"+\", self.x)'],
    ['logical', '(super.x ??= \"n\", self.x)'],
    ['call', 'super.m()'],
    ['delete', 'delete super.x'],
    ['optional-call', 'super.m?.()'],
    ['increment', '(super.n++, self.n)'],
];
const SUPER_SITES = ['object-method', 'class-method', 'static-method', 'arrow-in-method', 'field-initializer'];

function superProp([[, proto], [op, expression], site]) {
    const body = `return ${expression};`;
    let make;
    switch (site) {
        case 'object-method': make = `const self = { f() { ${body} } }; Object.setPrototypeOf(self, ${proto}); const run = () => self.f();`; break;
        case 'class-method': make = `class C { f() { ${body} } } const self = new C(); Object.setPrototypeOf(C.prototype, ${proto}); const run = () => self.f();`; break;
        case 'static-method': make = `class C { static f() { ${body} } } const self = C; Object.setPrototypeOf(C, ${proto}); const run = () => C.f();`; break;
        case 'arrow-in-method': make = `const self = { f() { const g = () => { ${body} }; return g(); } }; Object.setPrototypeOf(self, ${proto}); const run = () => self.f();`; break;
        default: make = `let self; const P = ${proto}; class C { v = (self = this, Object.setPrototypeOf(C.prototype, P), (() => { ${body} })()); } const run = () => new C().v;`;
    }
    return `${HEAD}
const key = () => (log.push(\"key\"), \"x\");
${make}
attempt(\"${op}\", run);
print(log.join(\" | \"));`;
}

// --- parameter lists: defaults, closures, the TDZ and direct eval -----------------------------

const PARAMS = [
    ['closure-sees-param', 'a, f = () => a', 'a = 9; return [a, f()];'],
    ['body-var-shadows', 'a, f = () => a', 'var a = \"body\"; return [a, f()];'],
    ['tdz-forward', 'a = b, b = 1', 'return [a, b];'],
    ['tdz-self', 'a = a', 'return a;'],
    ['earlier-default', 'a = 1, b = a + 1, c = b * 2', 'return [a, b, c];'],
    ['destructure-defaults', '{ x = 1, y = x + 1 } = {}, [p = y, ...q] = []', 'return [x, y, p, q];'],
    ['destructure-getter', '{ a, b = (log.push(\"b default\"), a) } = { get a() { log.push(\"get a\"); return \"A\"; } }', 'return [a, b];'],
    ['arguments', 'a, b = arguments.length', 'return [a, b, arguments.length];'],
    ['eval-reads-param', 'a, b = eval(\"a + 1\")', 'return [a, b];'],
    ['eval-var-in-params', 'a = eval(\"var z = 5; z\"), b = () => typeof z', 'return [a, b(), typeof z];'],
    ['eval-in-body', 'a, f = () => a', 'eval(\"var a = 2\"); return [a, f()];'],
    ['closure-in-loop', 'n, fs = []', 'for (let i = 0; i < n; i++) fs.push(() => i); return fs.map((g) => g());'],
    ['rest-default', 'a = 1, ...rest', 'return [a, rest.length];'],
];
const CALL_ARGS = [['none', ''], ['undefined', 'undefined'], ['value', '3'], ['two', '3, 4'], ['null', 'null']];
const CALLERS = ['function', 'arrow', 'method', 'async', 'generator'];

function params([[name, list, body], [, args], caller]) {
    const head = caller === 'arrow' ? `const f = (${list}) => { ${body} };`
        : caller === 'method' ? `const holder = { m(${list}) { ${body} } }; const f = (...v) => holder.m(...v);`
        : caller === 'async' ? `async function f(${list}) { ${body} }`
        : caller === 'generator' ? `function* g(${list}) { ${body} } const f = (...v) => g(...v).next().value;`
        : `function f(${list}) { ${body} }`;
    // Arrows have no arguments object: a case reading it reads the enclosing function's. A direct
    // eval in a program with top-level await, which the async caller needs, is outside
    // Tinyscript's profile (refused at compile time), so those pairs print a fixed line.
    if (name === 'arguments' && caller === 'arrow') return `${HEAD}\nprint("arrow has no arguments");`;
    if (name.includes('eval') && caller === 'async') return `${HEAD}\nprint("no direct eval beside top-level await");`;
    const wrapped = head;
    return `${HEAD}
function scope() {
  ${wrapped}
  try { return f(${args}); } catch (e) { return \"threw \" + err(e); }
}
const got = scope();
log.push(show(${caller === 'async' ? 'got instanceof Promise ? "promise" : got' : 'got'}, 1));
${caller === 'async' ? 'if (got instanceof Promise) { try { log.push(show(await got, 1)); } catch (e) { log.push("rejected " + err(e)); } }' : ''}
print(log.join(\" | \"));`;
}

const SUITE = families([
    ['super-return', [BASE_RETURNS, DERIVED_BODIES, DERIVED_FIELDS], superReturn],
    ['privates', [PRIVATES, RECEIVERS, OPERATIONS], privates],
    ['key-order', [KEYS, MEMBERS, MEMBERS, MEMBERS], keyOrder],
    ['super-property', [SUPER_PROTOS, SUPER_OPS, SUPER_SITES], superProp],
    ['parameters', [PARAMS, CALL_ARGS, CALLERS], params],
]);
export const size = SUITE.size;

const name = (x) => (Array.isArray(x) ? x[0] : String(x));

export function make(index) {
    const { family, tuple, build } = SUITE.at(index);
    return {
        id: `classes:${index}`, suite: 'classes', lang: 'js', code: build(tuple),
        tags: { family, ...Object.fromEntries(tuple.map((x, i) => ['abcd'[i], name(x)])) },
    };
}

// Adding a private element to a non-extensible object is a TypeError under
// proposal-nonextensible-applies-to-private (Stage 3; PrivateFieldAdd and
// PrivateMethodOrAccessorAdd check IsExtensible first), which Tinyscript implements and test262
// tests; a Node.js without it stamps the frozen object, so its whole log after differs.
export const oracleDefects = [{
    probe: '(() => { class R { constructor(o) { return o; } } class S extends R { #p = 1; } try { new S(Object.freeze({})); return true; } catch { return false; } })()',
    applies: (c) => (c.tags.family === 'super-return' && ['frozen', 'non-extensible'].includes(c.tags.a) && c.tags.c.startsWith('private')) ||
        (c.tags.family === 'privates' && c.tags.b === 'frozen-stamped'),
    why: 'adds private elements to non-extensible objects (proposal-nonextensible-applies-to-private makes it a TypeError)',
}];
