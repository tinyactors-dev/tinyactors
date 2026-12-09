// Mutation during iteration and the protocols built-ins call back into: Map and Set changed while
// for-of, forEach and the Iterator helpers walk them; an ArrayBuffer resized or detached by a
// valueOf or a comparator in the middle of a TypedArray or DataView method; RegExps reached
// through Proxies, subclasses with their own exec, custom Symbol.replace/split/match/search
// objects and lastIndex coercions; and Array methods over holes, Proxies and elements whose getter
// changes the array. Each family is the product of its lists; a case prints its log.

import { families } from './prng.mjs';

const HEAD = `const log = [];
const err = (e) => (e instanceof Error ? e.name : "v:" + show(e, 0));
const attempt = (label, f) => { try { log.push(label + "=" + show(f(), 1)); } catch (e) { log.push(label + "!" + err(e)); } };`;

// --- Map and Set changed while iterated ---------------------------------------------------------

const COLLECTIONS = [
    ['map', 'new Map([[1, \"a\"], [2, \"b\"], [3, \"c\"], [4, \"d\"]])', 'c.set(K, \"n\")'],
    ['set', 'new Set([1, 2, 3, 4])', 'c.add(K)'],
];
// Walks: code that visits each entry, calling step(key) once per visit.
const WALKS = [
    ['for-of', 'for (const e of c) step(Array.isArray(e) ? e[0] : e);'],
    ['for-each', 'c.forEach((v, k) => step(k));'],
    ['keys-map', 'c.keys().map((k) => (step(k), k)).toArray();'],
    ['filter', 'c.keys().filter((k) => (step(k), true)).toArray();'],
    ['take', 'for (const k of c.keys().take(3)) step(k);'],
    ['drop', 'for (const k of c.keys().drop(1)) step(k);'],
    ['flat-map', 'c.keys().flatMap((k) => (step(k), [k])).toArray();'],
    ['zip', 'for (const [k, j] of Iterator.zip([c.keys(), c.keys()])) step(k + \"/\" + j);'],
    ['spread-entries', 'for (const e of [...c.entries()]) step(e[0]);'],
    ['iterator-from', 'for (const k of Iterator.from(c.values())) step(Array.isArray(k) ? k[0] : k);'],
];
const CHANGES = [
    ['none', ''],
    ['delete-current', 'c.delete(k);'],
    ['delete-next', 'c.delete(k + 1);'],
    ['delete-visited', 'c.delete(1);'],
    ['add', 'ADD(9);'],
    ['readd-current', 'c.delete(k); ADD(k);'],
    ['clear', 'c.clear();'],
    ['clear-add', 'c.clear(); ADD(7);'],
    ['delete-all-but-last', 'c.delete(1); c.delete(2); c.delete(3);'],
];

function collection([[, make, add], [, walk], [, change]]) {
    return `${HEAD}
const c = ${make};
const ADD = (K) => ${add};
let n = 0;
const step = (k) => {
  log.push(String(k));
  if (++n > 12) throw new RangeError("runaway");
  if (n === 2) { ${change} }
};
try { ${walk} } catch (e) { log.push("walk " + err(e)); }
log.push("size " + c.size, "keys " + [...c.keys()].join(","));
print(log.join(" | "));`;
}

// --- ArrayBuffers resized or detached under a method ------------------------------------------

// Buffers: [name, setup]. Each defines buf and ta (an Int16Array over it, 8 elements to start).
const BUFFERS = [
    ['fixed', 'const buf = new ArrayBuffer(16); const ta = new Int16Array(buf);'],
    ['resizable', 'const buf = new ArrayBuffer(16, { maxByteLength: 32 }); const ta = new Int16Array(buf, 0, 8);'],
    ['length-tracking', 'const buf = new ArrayBuffer(16, { maxByteLength: 32 }); const ta = new Int16Array(buf);'],
    ['offset-tracking', 'const buf = new ArrayBuffer(20, { maxByteLength: 32 }); const ta = new Int16Array(buf, 4);'],
];
// What the coercion does to the buffer.
const DEEDS = [
    ['nothing', ''],
    ['shrink', 'if (buf.resizable) buf.resize(6);'],
    ['shrink-zero', 'if (buf.resizable) buf.resize(0);'],
    ['grow', 'if (buf.resizable) buf.resize(28);'],
    ['detach', 'buf.transfer();'],
];
// Operations: an expression; V is a value whose valueOf does the deed and gives the number in it.
const OPERATIONS = [
    ['set-array', 'ta.set([V(1), 2, 3]), Array.from(ta)'],
    ['set-offset', 'ta.set([7, 8], V(2)), Array.from(ta)'],
    ['fill', 'ta.fill(V(5), 1, 4), Array.from(ta)'],
    ['fill-end', 'ta.fill(5, 1, V(6)), Array.from(ta)'],
    ['slice', 'Array.from(ta.slice(V(1), 5))'],
    ['subarray', '(() => { const s = ta.subarray(V(1), 5); return [s.length, Array.from(s)]; })()'],
    ['sort', 'Array.from(ta.sort((a, b) => (V(0), b - a)))'],
    ['to-sorted', 'Array.from(ta.toSorted((a, b) => (V(0), a - b)))'],
    ['index-of', 'ta.indexOf(0, V(1))'],
    ['last-index-of', 'ta.lastIndexOf(0, V(6))'],
    ['includes-undefined', 'ta.includes(undefined, V(0))'],
    ['join', 'ta.join({ toString() { V(0); return \"|\"; } })'],
    ['copy-within', 'ta.copyWithin(0, V(2)), Array.from(ta)'],
    ['at', 'ta.at(V(-1))'],
    ['with', 'Array.from(ta.with(V(1), 9))'],
    ['map', 'Array.from(ta.map((x, i) => (i === 1 && V(0), x + 1)))'],
    ['from-typed', 'Array.from(new Int8Array(ta, ...[]).map((x, i) => (i === 0 && V(0), x)))'],
    ['construct-from', 'Array.from(new Int16Array({ length: 3, get 0() { V(0); return 4; }, 1: ta.length, 2: 6 }))'],
    ['data-view-get', 'new DataView(buf).getInt16(V(2), true)'],
    ['data-view-set', '(() => { const dv = new DataView(buf); dv.setInt16(2, V(9), true); return dv.getInt16(2, true); })()'],
    ['to-base64', 'new Uint8Array(buf).toBase64({ get alphabet() { V(0); return \"base64\"; } })'],
    ['set-from-base64', '(() => { const u = new Uint8Array(buf); const r = u.setFromBase64(\"AQIDBA==\", { get lastChunkHandling() { V(0); return \"loose\"; } }); return [r.read, r.written, Array.from(u)]; })()'],
    ['from-base64', 'Array.from(Uint8Array.fromBase64(\"AQID\", { get alphabet() { V(0); return \"base64\"; } }))'],
];

function buffers([[, setup], [, deed], [, operation]]) {
    return `${HEAD}
${setup}
for (let i = 0; i < ta.length; i++) ta[i] = i * 3 - 4;
const V = (n) => ({ valueOf() { log.push("valueOf"); ${deed} return n; } });
attempt("op", () => (${operation}));
attempt("after", () => [buf.detached, buf.byteLength, ta.length, ta.byteOffset, Array.from(ta)]);
print(log.join(" | "));`;
}

// --- RegExp protocols --------------------------------------------------------------------------

// Matchers: an expression of FLAGS, logging what the protocol reads.
const MATCHERS = [
    ['plain', 'new RegExp(\"a(b)?\", FLAGS)'],
    ['proxy', 'new Proxy(new RegExp(\"a(b)?\", FLAGS), { get(t, k, r) { log.push(\"get \" + String(k)); const v = Reflect.get(t, k, t); return typeof v === \"function\" ? v.bind(t) : v; }, set(t, k, v) { log.push(\"set \" + String(k) + \"=\" + show(v, 0)); return Reflect.set(t, k, v, t); } })'],
    ['exec-override', '(() => { const r = new RegExp(\"a(b)?\", FLAGS); const exec = r.exec; r.exec = function (s) { log.push(\"exec@\" + this.lastIndex); const m = exec.call(this, s); if (m) m.groups = { tag: \"g\" + m.index }; return m; }; return r; })()'],
    ['exec-object', '(() => { const r = new RegExp(\"a(b)?\", FLAGS); let calls = 0; r.exec = function () { log.push(\"exec\"); if (calls++ > 1) return null; this.lastIndex = (this.lastIndex | 0) + 2; return { index: calls, length: 2, 0: \"xy\", 1: undefined }; }; return r; })()'],
    ['subclass', '(() => { class R extends RegExp { exec(s) { log.push(\"sub exec\"); return super.exec(s); } } return new R(\"a(b)?\", FLAGS); })()'],
    ['species', '(() => { const r = new RegExp(\"a(b)?\", FLAGS); r.constructor = { [Symbol.species]: function (src, flags) { log.push(\"species \" + flags); return new RegExp(src, flags); } }; return r; })()'],
    ['last-index-object', '(() => { const r = new RegExp(\"a(b)?\", FLAGS); r.lastIndex = { valueOf() { log.push(\"lastIndex valueOf\"); return 3; } }; return r; })()'],
    ['custom-symbols', '({ [Symbol.match](s) { log.push(\"@@match\"); return [\"m\"]; }, [Symbol.matchAll](s) { log.push(\"@@matchAll\"); return [[\"x\"]][Symbol.iterator](); }, [Symbol.replace](s, r) { log.push(\"@@replace \" + typeof r); return \"R\"; }, [Symbol.search]() { log.push(\"@@search\"); return 9; }, [Symbol.split](s, l) { log.push(\"@@split \" + l); return [\"S\"]; }, get flags() { log.push(\"flags\"); return FLAGS; } })'],
    ['is-regexp-false', '(() => { const r = new RegExp(\"a(b)?\", FLAGS); r[Symbol.match] = false; return r; })()'],
];
const FLAG_SETS = ['', 'g', 'y', 'gy', 'gu', 'gv', 'gd', 'i'];
const STRING = '\"xab_ab😀a_aab\"';
const REGEXP_OPS = [
    ['match', `${STRING}.match(R)`],
    ['match-all', `[...${STRING}.matchAll(R)].map((m) => m.index + ":" + m[0])`],
    ['replace-string', `${STRING}.replace(R, "[$1|$&|$<tag>]")`],
    ['replace-function', `${STRING}.replace(R, (...a) => "<" + a.slice(0, -2).join(",") + ">")`],
    ['replace-all', `${STRING}.replaceAll(R, "-")`],
    ['search', `[${STRING}.search(R), R.lastIndex]`],
    ['split', `${STRING}.split(R, 4)`],
    ['exec-loop', '(() => { const out = []; for (let i = 0; i < 4; i++) { const m = RegExp.prototype.exec.call(R, STR); out.push(m ? m.index + ":" + m[0] : "null"); } return out; })()'.replaceAll('STR', STRING)],
    ['test-twice', `[R.test(${STRING}), R.lastIndex, R.test(${STRING}), R.lastIndex]`],
    ['symbol-replace-direct', `RegExp.prototype[Symbol.replace].call(R, ${STRING}, "#")`],
    ['symbol-split-direct', `RegExp.prototype[Symbol.split].call(R, ${STRING})`],
    ['flags-getter', 'Object.getOwnPropertyDescriptor(RegExp.prototype, "flags").get.call(R)'],
];

function regexps([[, matcher], flags, [op, expression]]) {
    return `${HEAD}
let R;
try { R = ${matcher.replaceAll('FLAGS', JSON.stringify(flags))}; } catch (e) { log.push("make " + err(e)); }
if (R !== undefined) attempt("${op}", () => ${expression});
print(log.join(" | "));`;
}

// --- Array methods over holes, Proxies and self-changing elements ------------------------------

const HOLDERS = [
    ['sparse', 'const a = [5, , 1, , 3];'],
    ['shrinking-getter', 'const a = [5, 4, 1, 2, 3]; Object.defineProperty(a, 1, { get() { log.push(\"get 1\"); a.length = 3; return 4; }, configurable: true });'],
    ['deleting-getter', 'const a = [5, 4, 1, 2, 3]; Object.defineProperty(a, 1, { get() { log.push(\"get 1\"); delete a[2]; return 4; }, configurable: true, enumerable: true });'],
    ['proto-element', 'const a = [5, , 1, , 3]; Object.setPrototypeOf(a, Object.create(Array.prototype, { 1: { get() { log.push(\"proto 1\"); return 9; }, configurable: true } }));'],
    ['proxy', 'const a = new Proxy([5, , 1, 2, 3], { get(t, k, r) { if (typeof k === \"string\" && k !== \"constructor\") log.push(\"get \" + k); return Reflect.get(t, k, r); }, has(t, k) { log.push(\"has \" + String(k)); return Reflect.has(t, k); }, deleteProperty(t, k) { log.push(\"delete \" + k); return Reflect.deleteProperty(t, k); }, set(t, k, v, r) { log.push(\"set \" + k); return Reflect.set(t, k, v, r); } });'],
    ['array-like', 'const a = { length: 5, 0: 5, 2: 1, 3: 2, 4: 3 };'],
    ['growing-length', 'const a = [5, 4, 1]; let grown = false; Object.defineProperty(a, 0, { get() { if (!grown) { grown = true; a.push(8, 7); log.push(\"grew\"); } return 5; }, configurable: true, enumerable: true });'],
    ['nested', 'const a = [5, [4, , [1, [2]]], , 3];'],
    ['species', 'const a = [5, 4, 1, 2, 3]; a.constructor = { [Symbol.species]: function (n) { log.push(\"species \" + n); return { length: 0 }; } };'],
];
const ARRAY_OPS = [
    ['sort', 'Array.prototype.sort.call(a)'],
    ['sort-compare', 'Array.prototype.sort.call(a, (x, y) => (y ?? 0) - (x ?? 0))'],
    ['to-sorted', 'Array.prototype.toSorted.call(a)'],
    ['splice', 'Array.prototype.splice.call(a, 1, 2, \"x\")'],
    ['to-spliced', 'Array.prototype.toSpliced.call(a, 1, 1)'],
    ['flat', 'Array.prototype.flat.call(a, 2)'],
    ['flat-map', 'Array.prototype.flatMap.call(a, (x, i) => [i, x])'],
    ['reduce', 'Array.prototype.reduce.call(a, (s, x, i) => s + \"/\" + i + \":\" + x, \"\")'],
    ['reduce-right', 'Array.prototype.reduceRight.call(a, (s, x, i) => s + \"/\" + i + \":\" + x)'],
    ['join', 'Array.prototype.join.call(a, \"-\")'],
    ['concat', '[0].concat(a, [9])'],
    ['from', 'Array.from(a)'],
    ['index-of', '[Array.prototype.indexOf.call(a, undefined), Array.prototype.includes.call(a, undefined), Array.prototype.lastIndexOf.call(a, 3)]'],
    ['copy-within', 'Array.prototype.copyWithin.call(a, 0, 2)'],
    ['reverse', 'Array.prototype.reverse.call(a)'],
    ['map', 'Array.prototype.map.call(a, (x, i) => i + \":\" + x)'],
    ['filter', 'Array.prototype.filter.call(a, (x) => x !== 4)'],
    ['find-last', 'Array.prototype.findLastIndex.call(a, (x) => x === undefined)'],
    ['with', 'Array.prototype.with.call(a, 1, \"w\")'],
    ['keys', '[...Array.prototype.keys.call(a)]'],
    ['entries-values', '[...Array.prototype.values.call(a)]'],
    ['shift', '[Array.prototype.shift.call(a), Array.prototype.unshift.call(a, \"u\")]'],
    ['from-async', 'FROM_ASYNC'],
];

function arrays([[, holder], [op, expression]]) {
    const asynchronous = expression === 'FROM_ASYNC';
    return `${HEAD}
${holder}
${asynchronous
        ? 'try { log.push("op=" + show(await Array.fromAsync(a, async (x) => x), 1)); } catch (e) { log.push("op!" + err(e)); }'
        : `attempt("${op}", () => ${expression});`}
attempt("after", () => { const out = []; for (let i = 0; i < Math.min(Number(a.length), 9); i++) out.push(Object.hasOwn(a, i) ? show(a[i], 0) : "_"); return [a.length, out.join(",")]; });
print(log.join(" | "));`;
}

const SUITE = families([
    ['collection', [COLLECTIONS, WALKS, CHANGES], collection],
    ['buffer', [BUFFERS, DEEDS, OPERATIONS], buffers],
    ['regexp', [MATCHERS, FLAG_SETS, REGEXP_OPS], regexps],
    ['array', [HOLDERS, ARRAY_OPS], arrays],
]);
export const size = SUITE.size;

const name = (x) => (Array.isArray(x) ? x[0] : String(x));

export function make(index) {
    const { family, tuple, build } = SUITE.at(index);
    return {
        id: `protocols:${index}`, suite: 'protocols', lang: 'js', code: build(tuple),
        tags: { family, ...Object.fromEntries(tuple.map((x, i) => ['abcd'[i], name(x)])) },
    };
}

// What this oracle lacks or gets wrong, each found by a probe:
// - Iterator.zip (the joint-iteration proposal, Stage 3): absent, so its walks throw a TypeError.
// - Uint8Array's base64 methods (Node.js 22): absent.
// - RegExp.prototype[@@replace] reads flags (22.2.6.11 step 7, since ES2025); Node.js 22 reads global
//   and unicode, so a Proxy's or an object's log of the Gets differs.
// - RegExp.prototype[@@split] advances by a code point under v as under u (22.2.6.14, unicodeMatching);
//   V8 only under u, so a custom exec is called once more inside a surrogate pair.
// - RegExp.prototype.flags reads unicodeSets before sticky (22.2.6.4 steps 4 to 19: d g i m s u v y);
//   V8 reads sticky first, so a Proxy's log of the Gets differs.
export const oracleDefects = [{
    probe: 'typeof Uint8Array.fromBase64 !== "function"',
    applies: (c) => c.tags.family === 'buffer' && c.tags.c.includes('base64'),
    why: 'has no Uint8Array base64 methods',
}, {
    probe: '(() => { const log = []; const p = new Proxy(/a/g, { get(t, k) { log.push(String(k)); return Reflect.get(t, k, t); } }); try { RegExp.prototype[Symbol.replace].call(p, "a", "b"); } catch {} return !log.includes("flags"); })()',
    applies: (c) => c.tags.family === 'regexp' && ['proxy', 'custom-symbols'].includes(c.tags.a) && c.tags.c === 'symbol-replace-direct',
    why: 'reads global and unicode in RegExp.prototype[@@replace] (ECMA-262 22.2.6.11 reads flags)',
}, {
    probe: 'typeof Iterator.zip !== "function"',
    applies: (c) => c.tags.family === 'collection' && c.tags.b === 'zip',
    why: 'has no Iterator.zip',
}, {
    probe: `(() => { const log = []; const p = new Proxy(/a/, { get(t, k) { log.push(String(k)); return Reflect.get(t, k, t); } });
  Object.getOwnPropertyDescriptor(RegExp.prototype, "flags").get.call(p); return log.indexOf("sticky") < log.indexOf("unicodeSets"); })()`,
    applies: (c) => c.tags.family === 'regexp' && c.tags.a === 'proxy' && c.tags.c === 'flags-getter',
    why: 'reads sticky before unicodeSets in RegExp.prototype.flags (ECMA-262 22.2.6.4 reads v, then y)',
}, {
    probe: `(() => { let calls = 0; class R extends RegExp { exec(s) { calls++; return super.exec(s); } }
  RegExp.prototype[Symbol.split].call(new R("x", "v"), "\\u{1F600}"); return calls !== 1; })()`,
    applies: (c) => c.tags.family === 'regexp' && c.tags.a === 'subclass' && c.tags.b.includes('v') && c.tags.c.includes('split'),
    why: 'advances @@split by a code unit, not a code point, under the v flag (ECMA-262 22.2.6.14)',
}];
