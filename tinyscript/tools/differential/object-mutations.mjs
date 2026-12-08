// Object mutations (after Bun's test/aot/fuzz/object-mutations.ts): the cross product of a
// holder, its integrity level, a mutation done in the middle of a warm read/write loop, and a
// language. The loop reads and writes the same property each iteration, so a compiler or an
// inline cache that kept a shape across the mutation prints a different trace. The TypeScript
// cases annotate the holder with a shape and then break it at run time through `as any`.

import { productAt, productSize } from './prng.mjs';

// Holders: [name, JavaScript, TypeScript type, TypeScript declarations].
export const HOLDERS = [
    ['plain', '{ a: 1, b: 2 }', 'Shape', ''],
    ['instance', 'new Holder()', 'Holder', ''],
    ['create-proto', 'Object.create(proto, { a: { value: 1, writable: true, enumerable: true, configurable: true }, b: { value: 2, writable: true, enumerable: true, configurable: true } })', 'Shape', ''],
    ['null-proto', 'Object.assign(Object.create(null), { a: 1, b: 2 })', 'Shape', ''],
    ['array', '[1, 2, 3, 4]', 'number[]', ''],
    ['int32array', 'new Int32Array([1, 2, 3, 4])', 'Int32Array', ''],
];

export const INTEGRITY = [
    ['extensible', ''],
    ['prevent-extensions', 'Object.preventExtensions(o);'],
    ['seal', 'Object.seal(o);'],
    ['freeze', 'Object.freeze(o);'],
];

// Mutations, done once when i === 25. K is the key the loop uses ("a", or 1 for the indexed holders).
export const MUTATIONS = [
    ['none', ''],
    ['add', 'o.extra = 9;'],
    ['delete', 'delete o[K];'],
    ['to-getter', 'Object.defineProperty(o, K, { get() { return 100; }, set(v) { trace.push(\"set:\" + v); }, configurable: true });'],
    ['read-only', 'Object.defineProperty(o, K, { writable: false });'],
    ['set-prototype', 'Object.setPrototypeOf(o, { a: \"proto-a\", 1: \"proto-1\", extra: \"proto-extra\" });'],
    ['shadow-proto', 'proto.a = \"shadowed\"; Object.prototype.zz = 1;'],
    ['delete-proto', 'delete proto.a; delete Holder.prototype.m;'],
    ['shrink', 'if (Array.isArray(o)) o.length = 1; else o.b = undefined;'],
    ['hole', 'if (Array.isArray(o)) delete o[0]; else delete o.b;'],
    ['array-proto-accessor', 'Object.defineProperty(Array.prototype, 0, { get() { return \"from-proto\"; }, configurable: true });'],
    // Type lies: the TypeScript form says number and stores something else, through a cast, an
    // annotated binding, and a double cast to the holder's own shape. A third element is the
    // JavaScript form, where it is not the TypeScript form without its types.
    ['type-lie', '(o as any)[K] = \"str\";'],
    ['type-lie-binding', 'const lie: number = \"str\" as any; (o as any)[K] = lie; (o as any).b = lie;', 'const lie = \"str\"; o[K] = lie; o.b = lie;'],
    ['type-lie-shape', '(o as unknown as { a: number; b: number }).a = {} as unknown as number; (o as unknown as { b: number }).b = 2n as unknown as number;', 'o.a = {}; o.b = 2n;'],
];

export const LANGS = ['js', 'ts'];

const LISTS = [HOLDERS, INTEGRITY, MUTATIONS, LANGS];
export const size = () => productSize(LISTS);

export function make(index) {
    const [[holder, holderCode, type], [integrity, freeze], [mutation, mutate, mutateJS], lang] = productAt(LISTS, index);
    const indexed = holder === 'array' || holder === 'int32array';
    const key = indexed ? '1' : '"a"';
    const ts = lang === 'ts';
    const t = (annotation) => (ts ? annotation : '');
    const mutateCode = (ts ? mutate : (mutateJS ?? mutate.replaceAll('(o as any)', 'o'))).replaceAll('K', key);
    const code = `${ts ? 'interface Shape { a: number; b: number; extra?: number; [k: string]: unknown }\n' : ''}class Holder {
  a${t(': number')} = 1;
  b${t(': number')} = 2;
  m()${t(': number')} { return this.a + 1; }
}
const proto${t(': any')} = { a: "proto-a", m() { return "proto-m"; } };
const trace${t(': string[]')} = [];
const o${t(`: ${type}`)} = ${holderCode};
${freeze}
const K = ${key};
let sum${t(': unknown')} = 0;
try {
  for (let i${t(': number')} = 0; i < 50; i++) {
    if (i === 25) {
      try { ${mutateCode} trace.push("mutated"); } catch (e) { trace.push("mutate:" + (e${t(' as Error')}).name); }
    }
    try { (o${t(' as any')})[K] = i; } catch (e) { if (i === 0 || i === 25 || i === 49) trace.push("write" + i + ":" + (e${t(' as Error')}).name); }
    const v${t(': unknown')} = (o${t(' as any')})[K];
    if (i === 0 || i === 24 || i === 25 || i === 26 || i === 49) trace.push(i + "=" + show(v, 0));
    if (typeof v === "number") sum = (sum${t(' as number')}) + v;
  }
} finally {
  if (${mutation === 'shadow-proto' ? 'true' : 'false'}) delete (Object.prototype${t(' as any')}).zz;
  if (${mutation === 'array-proto-accessor' ? 'true' : 'false'}) delete (Array.prototype${t(' as any')})[0];
}
print(trace.join(" "));
// TestIntegrityLevel (ECMA-262 7.3.16) from the descriptors, then whether isFrozen and isSealed agree with it.
const descriptors = Reflect.ownKeys(o).map((k) => Reflect.getOwnPropertyDescriptor(o, k)${t('!')});
const sealed = !Object.isExtensible(o) && descriptors.every((d) => !d.configurable);
const frozen = sealed && descriptors.every((d) => !("value" in d) || !d.writable);
print(sum, Object.keys(o).join(","), frozen, sealed, Object.isExtensible(o));
print(Object.isFrozen(o) === frozen && Object.isSealed(o) === sealed ? "integrity agrees with descriptors" : "integrity disagrees with descriptors");
print(o);
print(typeof (o${t(' as any')}).m === "function" ? (o${t(' as any')}).m() : "no m");`;
    return {
        id: `mutations:${index}`, suite: 'mutations', lang, code,
        tags: { holder, integrity, mutation, lang },
    };
}

// V8's Object.isSealed contradicts its own descriptors for a non-extensible typed array, whose elements
// are configurable (V2). Only the oracle saying "disagrees" where the engine says "agrees" is
// accepted: the engine's line is then ECMA-262's.
export function same(expected, actual) {
    return expected === '"integrity disagrees with descriptors"' && actual === '"integrity agrees with descriptors"';
}

// Object.seal of a typed array with elements must throw (its elements cannot become non-configurable,
// 10.4.5.3); Node.js 22 seals it, so the whole trace after differs.
export const oracleDefects = [{
    probe: '(() => { try { Object.seal(new Int32Array(1)); return true; } catch { return false; } })()',
    applies: (c) => c.tags.holder === 'int32array' && c.tags.integrity === 'seal',
    why: 'seals a typed array with elements, which ECMA-262 makes a TypeError (10.4.5.3)',
}, {
    // Making one element of a sealed array read-only makes V8 report its other elements configurable
    // again, so the descriptors, Object.keys's line and isSealed all differ from ECMA-262's.
    probe: '(() => { const a = [1, 2]; Object.seal(a); Object.defineProperty(a, 1, { writable: false }); return Reflect.getOwnPropertyDescriptor(a, 0).configurable; })()',
    applies: (c) => c.tags.holder === 'array' && c.tags.integrity === 'seal' && c.tags.mutation === 'read-only',
    why: 'makes the other elements of a sealed array configurable when one is made read-only',
}];
