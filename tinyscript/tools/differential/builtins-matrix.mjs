// The built-ins matrix (after Bun's test/aot/builtins/differential/instances.ts): a value of
// every ECMA-262 value family passed to an everyday built-in. Each case prints the call's result,
// or the name of the error it threw, so the comparison holds both the value and the error class.

import { productAt, productSize } from './prng.mjs';

// Values: [name, expression]. Each case makes its value afresh.
export const VALUES = [
    ['undefined', 'undefined'],
    ['null', 'null'],
    ['true', 'true'],
    ['zero', '0'],
    ['negative-zero', '-0'],
    ['fraction', '-12.75'],
    ['nan', 'NaN'],
    ['infinity', 'Infinity'],
    ['bigint', '12345678901234567890n'],
    ['string', '"a,b,c"'],
    ['empty-string', '""'],
    ['numeric-string', '" 0x1F "'],
    ['symbol', 'Symbol("s")'],
    ['boxed-number', '(() => { const v = new Number(3); v.valueOf = () => 8; return v; })()'],
    ['boxed-string', '(() => { const v = new String("xy"); v.toString = () => "zz"; return v; })()'],
    ['to-primitive', '({ [Symbol.toPrimitive](hint) { return hint === "number" ? 4 : "prim:" + hint; } })'],
    ['plain-object', '({ a: 1, b: [2, 3] })'],
    ['proxy', 'new Proxy({ a: 1, length: 2, 0: "x", 1: "y" }, {})'],
    ['revoked-proxy', '(() => { const r = Proxy.revocable({}, {}); r.revoke(); return r.proxy; })()'],
    ['array-like', '({ length: 3, 0: "p", 1: "q", 2: "r" })'],
    ['iterable', '({ *[Symbol.iterator]() { yield 1; yield 2; yield 3; } })'],
    ['thenable', '({ then(resolve) { resolve("thenable"); } })'],
    ['set-like', '({ size: 2, has: (v) => v === 1, keys: () => [1, 9][Symbol.iterator]() })'],
    ['array', '[3, 1, 2]'],
    ['map', 'new Map([["k", 1], ["j", 2]])'],
    ['set', 'new Set([1, 2, 3])'],
    ['weak-map', 'new WeakMap()'],
    ['typed-array', 'new Uint8Array([1, 2, 250])'],
    ['array-buffer', 'new ArrayBuffer(4)'],
    ['data-view', 'new DataView(new ArrayBuffer(4))'],
    ['date', 'new Date(1700000000000)'],
    ['invalid-date', 'new Date(NaN)'],
    ['regexp', '/a(b)?/gi'],
    ['promise', 'Promise.resolve(7)'],
    ['error', 'new RangeError("bad")'],
    ['disposable-stack', 'new DisposableStack()'],
    ['url', 'new URL("https://example.com/a?b=1#c")'],
    ['headers', 'new Headers({ "x-a": "1" })'],
    ['number-format', 'new Intl.NumberFormat("en")'],
    ['duration', 'Temporal.Duration.from({ hours: 1, minutes: 30 })'],
    ['function', 'function named(a, b) { return a + b; }'],
];

// Built-ins: [name, expression of V]. An `await` makes the case asynchronous.
export const CALLS = [
    ['Array.from', 'Array.from(V)'],
    ['Array.isArray', 'Array.isArray(V)'],
    ['Array.of', 'Array.of(V).length'],
    ['Array.prototype.includes', '[1, \"a,b,c\", V].includes(V)'],
    ['Array.prototype.indexOf', '[0, V].indexOf(V)'],
    ['Array.prototype.flat', '[V, [V]].flat().length'],
    ['Object.keys', 'Object.keys(V)'],
    ['Object.entries', 'Object.entries(V)'],
    ['Object.getPrototypeOf', 'Object.prototype.toString.call(Object.getPrototypeOf(V))'],
    ['Object.prototype.toString', 'Object.prototype.toString.call(V)'],
    ['Object.fromEntries', 'Object.fromEntries(V)'],
    ['Object.groupBy', 'Object.groupBy(V, (x) => typeof x)'],
    ['Object.is', 'Object.is(V, V)'],
    ['Reflect.ownKeys', 'Reflect.ownKeys(V)'],
    ['Reflect.has', 'Reflect.has(V, "length")'],
    ['JSON.stringify', 'JSON.stringify(V)'],
    ['JSON.stringify-indent', 'JSON.stringify({ v: V }, null, 1)'],
    ['JSON.parse', 'JSON.parse(V)'],
    ['Math.max', 'Math.max(V, 1)'],
    ['Math.round', 'Math.round(V)'],
    ['Math.sign', 'Math.sign(V)'],
    ['Number', 'Number(V)'],
    ['Number.isInteger', 'Number.isInteger(V)'],
    ['Number.prototype.toFixed', 'Number.prototype.toFixed.call(V, 2)'],
    ['String', 'String(V)'],
    ['String.prototype.padStart', '"ab".padStart(V, "-")'],
    ['String.prototype.at', '"abc".at(V)'],
    ['String.raw', 'String.raw({ raw: V }, 0, 1)'],
    ['template', '`${V}`'],
    ['BigInt', 'BigInt(V)'],
    ['BigInt.asIntN', 'BigInt.asIntN(8, V)'],
    ['Date', 'new Date(V).getTime()'],
    ['Date.prototype.toISOString', 'Date.prototype.toISOString.call(V)'],
    ['RegExp', 'String(new RegExp(V))'],
    ['RegExp.prototype.test', '/b/.test(V)'],
    ['Map', 'new Map(V).size'],
    ['Map.groupBy', 'Map.groupBy(V, (x) => typeof x).size'],
    ['Set', 'new Set(V).size'],
    ['Set.prototype.union', '[...new Set([1, 5]).union(V)]'],
    ['Uint8Array', 'Array.from(new Uint8Array(V))'],
    ['Float64Array.from', 'Array.from(Float64Array.from(V))'],
    ['Promise.resolve', 'await Promise.race([Promise.resolve(V), ticks(5)])'],
    ['Promise.all', 'await Promise.race([Promise.all(V), ticks(5)])'],
    ['parseInt', 'parseInt(V)'],
    ['parseFloat', 'parseFloat(V)'],
    ['isNaN', 'isNaN(V)'],
    ['encodeURI', 'encodeURI(V)'],
    ['encodeURIComponent', 'encodeURIComponent(V)'],
    ['btoa', 'btoa(V)'],
    ['atob', 'atob(V)'],
    ['structuredClone', 'structuredClone(V)'],
    ['loose-equal', 'V == 0'],
    ['typeof', 'typeof V'],
    ['plus', 'V + 1'],
];

const LISTS = [VALUES, CALLS];
export const size = () => productSize(LISTS);

// What ECMA-262 leaves to the implementation, compared only as far as it is defined:
// - V3: Date.parse of a string in neither of its formats (21.4.3.2: "implementation-specific
//   heuristics"), here String([3, 1, 2]) and String(new Uint8Array([1, 2, 250])), which V8 reads
//   as dates: only that the time value is a number.
// - V4: an Error's own "stack", which no edition of ECMA-262 defines: left out of its own keys.
// - F5: btoa of a Date's text, whose time zone name is implementation-defined (21.4.4.41.3): decoded
//   again, so normalizeOracle can drop the name.
const DEFINED_AS_FAR_AS = {
    'array Date': 'typeof new Date(V).getTime()',
    'typed-array Date': 'typeof new Date(V).getTime()',
    'error Reflect.ownKeys': 'Reflect.ownKeys(V).filter((k) => k !== "stack")',
    'date btoa': 'atob(btoa(V))',
};

export function make(index) {
    const [[value, valueCode], [call, callCode]] = productAt(LISTS, index);
    const expression = DEFINED_AS_FAR_AS[`${value} ${call}`] ?? callCode;
    // An await in the call is a top-level await inside the case's try, so cases keep their order.
    const code = `const value = ${valueCode};\nprint(${expression.replaceAll('V', 'value')});`;
    return {
        id: `builtins:${index}`, suite: 'builtins', lang: 'js', code,
        tags: { value, call },
    };
}

// TimeZoneString's name (ECMA-262 21.4.4.41.3) is implementation-defined and may be empty: Node.js
// writes "GMT+0000 (Coordinated Universal Time)", Tinyscript, which keeps no zone names, "GMT+0000".
// The name after an offset is dropped from the oracle's line, as text and percent-encoded; the offset
// stays compared.
export function normalizeOracle(line) {
    return line.replace(/(GMT(?:[+-]|%2B)\d{4})(?: |%20)\((?:[^()%]|%20)*\)/g, '$1');
}

// Globals this oracle may lack: their cases would compare a ReferenceError of the oracle's.
export const oracleDefects = [
    ['disposable-stack', 'DisposableStack'],
    ['duration', 'Temporal'],
].map(([value, global]) => ({
    probe: `typeof ${global} === "undefined"`,
    applies: (c) => c.tags.value === value,
    why: `has no ${global}`,
}));
