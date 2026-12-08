// The Proxy sweep (after Bun's test/aot/fuzz/write-proxy-trap-sweep.ts): the cross product of
// a target, a trap, a handler shape, where the proxy is kept, a deed done to it, and a loop
// regime. Each case prints the trap log of its last iteration and the deed's result.

import { productAt, productSize } from './prng.mjs';

export const TARGETS = [
    ['object', '{ a: 1, b: 2 }'],
    ['empty', '{}'],
    ['array', '[3, 1, 2]'],
    ['sparse', '[1, , 3]'],
    ['function', 'function F(x, y) { return [typeof this, x, y]; }'],
    ['instance', 'new (class C { constructor() { this.a = 1; } m() { return 2; } })()'],
    ['proxy', 'new Proxy({ a: 1, b: 2 }, {})'],
    ['frozen', 'Object.freeze({ a: 1, b: 2 })'],
    ['accessors', '{ get a() { return 10; }, set a(v) { this.b = v; }, b: 2 }'],
    ['map', "new Map([['a', 1]])"],
    ['set', 'new Set([1, 2])'],
    ['null-proto', 'Object.assign(Object.create(null), { a: 1, b: 2 })'],
    ['int32array', 'new Int32Array([1, 2, 3])'],
    ['regexp', '/abc/g'],
    ['date', 'new Date(1700000000000)'],
];

export const TRAPS = ['get', 'set', 'has', 'deleteProperty', 'ownKeys', 'getOwnPropertyDescriptor', 'defineProperty',
    'getPrototypeOf', 'setPrototypeOf', 'isExtensible', 'preventExtensions', 'apply', 'construct'];

// What a custom trap returns, and what a trap returns that breaks the trap's invariants (on a
// target with nonconfigurable or nonextensible state; elsewhere it may be allowed).
const CUSTOM = {
    get: '42', set: 'true', has: 'true', deleteProperty: 'true', ownKeys: '["a", "z"]',
    getOwnPropertyDescriptor: '({ value: 7, writable: true, enumerable: true, configurable: true })',
    defineProperty: 'true', getPrototypeOf: 'Array.prototype', setPrototypeOf: 'true',
    isExtensible: 'Reflect.isExtensible(args[0])', preventExtensions: 'false', apply: '"applied"', construct: '({ built: 1 })',
};
const BROKEN = {
    get: '"lie"', set: 'true', has: 'false', deleteProperty: 'true', ownKeys: '[]',
    getOwnPropertyDescriptor: '({ value: 1, writable: false, enumerable: false, configurable: false })',
    defineProperty: 'true', getPrototypeOf: '({})', setPrototypeOf: 'true',
    isExtensible: '!Reflect.isExtensible(args[0])', preventExtensions: 'true', apply: '1', construct: '1',
};

// Handler shapes, each a function of the trap's name giving the handler's expression. `forward`
// is the logging forwarder the case defines.
export const SHAPES = [
    ['empty', () => '{}'],
    ['logging', (trap) => `{ ${trap}: forward }`],
    ['custom', (trap) => `{ ${trap}(...args) { log.push("${trap}"); return ${CUSTOM[trap]}; } }`],
    ['handler-getter', (trap) => `{ get ${trap}() { log.push("lookup ${trap}"); return forward; } }`],
    ['proxy-handler', (trap) => `new Proxy({}, { get(_, k) { log.push("handler." + String(k)); return k === "${trap}" ? forward : undefined; } })`],
    ['throws', (trap) => `{ ${trap}() { log.push("${trap}"); throw new TrapError("${trap}"); } }`],
    ['revokes', (trap) => `{ ${trap}(...args) { log.push("${trap}"); revoke(); return Reflect.${trap}(...args); } }`],
    ['invariant', (trap) => `{ ${trap}(...args) { log.push("${trap}"); return ${BROKEN[trap]}; } }`],
];

// Where the proxy is kept: setup statements and the expression a deed works on.
export const PLACES = [
    ['direct', '', 'p'],
    ['prototype', 'const child = Object.create(p);', 'child'],
    ['element', 'const holder = [0, p];', 'holder[1]'],
    ['argument', '', null], // the deed runs on the parameter of a callback that [p].map calls
];

// Deeds: an expression of X, the place's expression.
export const DEEDS = [
    ['get', 'X.a'],
    ['set', '(X.a = 5, X.a)'],
    ['delete', 'delete X.a'],
    ['in', '"a" in X'],
    ['keys', 'Object.keys(X)'],
    ['entries', 'Object.entries(X)'],
    ['assign', 'Object.assign({}, X)'],
    ['descriptors', 'Object.getOwnPropertyDescriptors(X)'],
    ['define', 'Object.defineProperty(X, "q", { value: 1, writable: true, enumerable: true, configurable: true }) === X'],
    ['reflect-get', 'Reflect.get(X, "b")'],
    ['reflect-set', 'Reflect.set(X, "b", 9)'],
    ['reflect-has', 'Reflect.has(X, "length")'],
    ['reflect-own-keys', 'Reflect.ownKeys(X)'],
    ['reflect-get-prototype', 'Reflect.getPrototypeOf(X) === Object.prototype'],
    ['reflect-set-prototype', 'Reflect.setPrototypeOf(X, null)'],
    ['reflect-is-extensible', 'Reflect.isExtensible(X)'],
    ['reflect-prevent-extensions', 'Reflect.preventExtensions(X)'],
    ['reflect-descriptor', 'Reflect.getOwnPropertyDescriptor(X, "a")'],
    ['reflect-delete', 'Reflect.deleteProperty(X, "b")'],
    ['reflect-apply', 'Reflect.apply(X, null, [1])'],
    ['reflect-construct', 'Reflect.construct(X, [1])'],
    ['object-spread', '({ ...X })'],
    ['array-spread', '[...X]'],
    ['destructure', '(() => { const { a, ...rest } = X; return [a, rest]; })()'],
    ['for-in', '(() => { const keys = []; for (const k in X) keys.push(k); return keys; })()'],
    ['string', 'String(X)'],
    ['plus', '+X'],
    ['template', '`${X}`'],
    ['call', 'X(1, 2)'],
    ['new', 'new X(1)'],
    ['json', 'JSON.stringify(X)'],
    ['map', 'Array.prototype.map.call(X, (v) => v)'],
    ['sort', 'Array.prototype.sort.call(X)'],
    ['slice', 'Array.prototype.slice.call(X, 1)'],
    ['pop', 'Array.prototype.pop.call(X)'],
    ['join', 'Array.prototype.join.call(X, "-")'],
    ['concat', '[0].concat(X)'],
    ['to-string-tag', 'Object.prototype.toString.call(X)'],
    ['is-frozen', 'Object.isFrozen(X)'],
    ['private', '(() => { class K { #f = 1; static read(o) { return #f in o ? o.#f : "none"; } } return K.read(X); })()'],
];

export const REGIMES = [['cold', 1], ['warm', 50]];

const LISTS = [TARGETS, TRAPS, SHAPES, PLACES, DEEDS, REGIMES];
export const size = () => productSize(LISTS);

// V1: EnumerateObjectProperties (ECMA-262 14.7.5.9) leaves when for-in reads the prototype to the
// implementation: V8 calls getPrototypeOf before it tests the first key, Tinyscript after the last.
// A for-in's log prints its getPrototypeOf entries apart, after " | "; every other trap keeps its
// order and its count, so a key's getOwnPropertyDescriptor called twice still shows.
export function make(index) {
    const [[target, targetCode], trap, [shape, handler], [place, setup, expression], [deed, deedCode], [regime, times]] = productAt(LISTS, index);
    const act = expression === null
        ? `[p].map((x) => ${deedCode.replaceAll('X', 'x')})[0]`
        : deedCode.replaceAll('X', expression);
    const code = `const log = [];
class TrapError extends Error { constructor(m) { super(m); this.name = "TrapError"; } }
const key = (k) => (typeof k === "symbol" ? k.toString() : String(k));
const forward = function (...args) { log.push("${trap}" + (typeof args[1] === "string" || typeof args[1] === "symbol" ? " " + key(args[1]) : "")); return Reflect.${trap}.apply(Reflect, args); };
const target = ${targetCode};
let revoke;
const made = Proxy.revocable(target, ${handler(trap)});
revoke = made.revoke;
const p = made.proxy;
${setup}
let result;
for (let i = 0; i < ${times}; i++) {
  log.length = 0;
  try { result = ${act}; } catch (e) { result = "ERR:" + (e && e.name); }
}
print(${deed === 'for-in' ? 'log.filter((e) => !e.includes("getPrototypeOf")).join(",") + " | " + log.filter((e) => e.includes("getPrototypeOf")).join(",")' : 'log.join(",")'});
print(result);`;
    return {
        id: `proxy:${index}`, suite: 'proxy', lang: 'js', code,
        tags: { target, trap, shape, place, deed, regime },
    };
}
