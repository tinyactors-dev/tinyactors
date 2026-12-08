// The grammar fuzzer (after Bun's test/aot/fuzz/grammar.ts): small strict modules made from
// seeded fragments (closures, classes with private fields and accessors, Proxies,
// try/catch/finally, generators, async/await, for-of, destructuring, spreads, TypedArrays,
// arithmetic and bit operations), each printing checkpoints. The TypeScript form of a case is the
// same program with type annotations that tsc accepts; its output must be the JavaScript form's.

import { Random, hash } from './prng.mjs';

const NUMBERS = ['0', '1', '-1', '2', '7', '-13', '255', '256', '65535', '2147483647', '-2147483648', '4294967295',
    '0.5', '-2.25', '1e21', '9007199254740993', 'NaN', 'Infinity', '-0'];
const ARITHMETIC = ['+', '-', '*', '/', '%', '**', '&', '|', '^', '<<', '>>', '>>>'];
const COMPARE = ['<', '<=', '===', '!==', '>', '>='];

// Each fragment: (random, t) => code, where t(annotation) is the annotation in TypeScript and
// nothing in JavaScript. A fragment's names live in its own block.
const FRAGMENTS = [
    function arithmetic(r, t) {
        const lines = [];
        for (let i = 0; i < 4; i++) {
            const a = r.pick(NUMBERS), b = r.pick(NUMBERS), op = r.pick(ARITHMETIC);
            lines.push(`{ const a${t(': number')} = ${a}, b${t(': number')} = ${b}; print(\"${op}\", a ${op} b, a ${r.pick(COMPARE)} b, Math.imul(a, b), (a | 0) + (b >>> 0)); }`);
        }
        return lines.join('\n');
    },
    function closures(r, t) {
        const n = r.range(1, 6), step = r.pick(NUMBERS.slice(0, 8));
        return `function counter(start${t(': number')})${t(': { next(): number; peek(): number }')} {
  let value = start;
  return { next: () => (value += ${step}), peek: () => value };
}
const c = counter(${r.pick(NUMBERS.slice(0, 6))});
const seen${t(': number[]')} = [];
for (let i = 0; i < ${n}; i++) seen.push(c.next());
const fns${t(': Array<() => number>')} = [];
for (let i = 0; i < 3; i++) fns.push(() => i * ${n});
print(seen, c.peek(), fns.map((f) => f()));`;
    },
    function classes(r, t) {
        const initial = r.pick(['0', '1', '2', '7', '255', '0.5']);
        const derived = r.chance(0.5);
        return `class Account {
  #balance${t(': number')} = ${initial};
  static count${t(': number')} = 0;
  constructor(public_${t(': string')}) { Account.count++; this.name = public_; }
  name${t(': string')};
  get balance()${t(': number')} { return this.#balance; }
  set balance(v${t(': number')}) { if (v < 0) throw new RangeError("negative"); this.#balance = v; }
  static isAccount(o${t(': object')})${t(': boolean')} { return #balance in o; }
  describe()${t(': string')} { return this.name + ":" + this.#balance; }
}
${derived ? `class Savings extends Account {
  rate${t(': number')} = ${r.pick(['0.5', '2', '-1'])};
  describe()${t(': string')} { return "S/" + super.describe() + "@" + this.rate; }
}
const acct = new Savings("s");` : 'const acct = new Account("a");'}
acct.balance = acct.balance + ${r.pick(['1', '10', '0.25'])};
print(acct.describe(), Account.isAccount(acct), Account.isAccount({}), Account.count, Object.keys(acct));
try { acct.balance = -${r.range(1, 9)}; } catch (e) { print("caught", (e${t(' as Error')}).name, (e${t(' as Error')}).message); }`;
    },
    function exceptions(r, t) {
        const where = r.int(4);
        return `const steps${t(': string[]')} = [];
function work(n${t(': number')})${t(': number')} {
  try {
    steps.push("try" + n);
    if (n === ${where}) throw new TypeError("at " + n);
    return n * 2;
  } catch (e) {
    steps.push("catch:" + (e${t(' as Error')}).message);
    ${r.chance(0.5) ? 'return -1;' : 'throw e;'}
  } finally {
    steps.push("finally" + n);
    ${r.chance(0.3) ? 'if (n === 2) return 99;' : ''}
  }
}
const results${t(': unknown[]')} = [];
for (let n = 0; n < 4; n++) { try { results.push(work(n)); } catch (e) { results.push("ERR:" + (e${t(' as Error')}).name); } }
print(steps.join(","), results);`;
    },
    function generators(r, t) {
        const end = r.range(2, 6), early = r.range(1, end);
        return `function* range(n${t(': number')})${t(': Generator<number, string, number | undefined>')} {
  let sent${t(': number | undefined')};
  try {
    for (let i = 0; i < n; i++) { sent = yield i * (sent ?? 1); }
  } finally { print("closed at", n); }
  return "done";
}
print([...range(${end})]);
const g = range(${end});
print(JSON.stringify(g.next()), JSON.stringify(g.next(${r.range(2, 5)})), JSON.stringify(g.next()));
for (const v of range(${end})) { if (v >= ${early}) break; }
print(JSON.stringify(g.return("early")), JSON.stringify(g.next()));`;
    },
    function asynchronous(r, t) {
        const delays = [r.int(3), r.int(3), r.int(3)];
        return `const order${t(': string[]')} = [];
async function job(name${t(': string')}, turns${t(': number')})${t(': Promise<string>')} {
  for (let i = 0; i < turns; i++) await null;
  order.push(name);
  if (name === "${r.pick(['b', 'x'])}") throw new SyntaxError(name);
  return name.toUpperCase();
}
const settled = await Promise.allSettled([job("a", ${delays[0]}), job("b", ${delays[1]}), job("c", ${delays[2]})]);
print(order, settled.map((s) => s.status === "fulfilled" ? s.value : (s.reason${t(' as Error')}).name));
try { print(await Promise.any([job("b", 0), Promise.reject(new Error("e"))])); } catch (e) { print("any", (e${t(' as Error')}).name, ((e${t(' as AggregateError')}).errors${t(' as Error[]')}).length); }`;
    },
    function iteration(r, t) {
        const pairs = Array.from({ length: r.range(1, 4) }, (_, i) => `[\"k${i}\", ${r.pick(NUMBERS.slice(0, 10))}]`);
        return `const m = new Map${t('<string, number>')}([${pairs.join(', ')}]);
const out${t(': string[]')} = [];
for (const [k, v] of m) out.push(k + "=" + v);
for (const [i, ch] of [..."${r.pick(['ab', 'héllo', '😀x', ''])}"].entries()) out.push(i + ch);
const { k0 = -1, ...rest }${t(': Record<string, number>')} = Object.fromEntries(m);
const [first, , ...others]${t(': number[]')} = [...m.values(), ${r.pick(NUMBERS.slice(0, 6))}];
print(out, k0, rest, first, others);`;
    },
    function spreads(r, t) {
        return `const base${t(': { a: number; b?: number; [k: string]: unknown }')} = { a: ${r.pick(NUMBERS.slice(0, 6))}, ${r.chance(0.5) ? 'b: 2, ' : ''}};
const merged = { ...base, ${r.chance(0.5) ? '...null, ' : ''}c: 3, a: base.a + 1 };
const list = [...[1, 2], ...\"xy\", ...new Set([3, 3, 4])];
const max = Math.max(...list.filter((v) => typeof v === "number")${t(' as number[]')});
function rest(first${t(': unknown')}, ...others${t(': unknown[]')})${t(': number')} { return others.length; }
print(merged, list, max, rest(...list), rest());`;
    },
    function typedArrays(r, t) {
        const kind = r.pick(['Int8Array', 'Uint8Array', 'Uint8ClampedArray', 'Int16Array', 'Uint32Array', 'Float32Array', 'Float64Array']);
        const values = Array.from({ length: 4 }, () => r.pick(NUMBERS));
        return `const ta${t(`: ${kind}`)} = new ${kind}([${values.join(', ')}]);
const sub = ta.subarray(1, 3);
sub[0] = ${r.pick(NUMBERS)};
print(Array.from(ta), ta.length, ta.byteLength, Array.from(sub));
print(Array.from(ta.slice().sort()), ta.indexOf(ta[2]), ta.join("|"));
const dv = new DataView(ta.buffer);
print(dv.getUint8(0), dv.byteLength);`;
    },
    function proxies(r, t) {
        const trap = r.pick(['get', 'has', 'set', 'ownKeys']);
        return `const hits${t(': string[]')} = [];
const target${t(': Record<string, number>')} = { x: 1, y: 2 };
const p = new Proxy(target, {
  ${trap}(...args${t(': any[]')}) { hits.push("${trap}:" + String(args[1] ?? "")); return (Reflect${t(' as any')}).${trap}(...args); },
});
const keys = Object.keys(p);
const has = "x" in p;
p.z = ${r.pick(NUMBERS.slice(0, 6))};
const sum = p.x + p.y;
print(hits.join(","), keys, has, sum, target);`;
    },
    function labels(r, t) {
        const n = r.range(2, 5), stop = r.int(n * n);
        return `const visits${t(': string[]')} = [];
outer: for (let i = 0; i < ${n}; i++) {
  for (let j = 0; j < ${n}; j++) {
    if (j === i) continue outer;
    if (i * ${n} + j === ${stop}) break outer;
    visits.push(i + "" + j);
  }
}
let w = 0, d = 10;
do { w++; d -= w; } while (d > 0);
switch (w % 3) { case 0: visits.push("zero"); case 1: visits.push("one"); break; default: visits.push("two"); }
print(visits, w, d);`;
    },
    function strings(r, t) {
        const s = r.pick(['\"Hello, World\"', '\"  trim me  \"', '\"a-b-c-d\"', '\"ÄÖü ß\"', '\"\"', '\"x\".repeat(5)']);
        return `const s${t(': string')} = ${s};
print(s.length, s.toUpperCase(), s.split(${r.pick(['\"-\"', '\"\"', '\",\"', '/\\\\s+/'])}), s.slice(${r.range(-3, 3)}), s.indexOf(\"${r.pick(['l', 'o', '-', 'z'])}\"));
print(s.replace(/[aeiou]/g, (m${t(': string')}) => m.toUpperCase()), s.at(-1), [...s].reverse().join(""), s.localeCompare("m"));
const tag = (strings${t(': TemplateStringsArray')}, ...vals${t(': unknown[]')})${t(': string')} => strings.raw.join("|") + vals.length;
print(tag\`a\${s.length}b\\n\${s}\`);`;
    },
];

// A case's program: its fragments in order, each in a block of its own.
function generate(seed, index, lang) {
    const r = new Random(hash('grammar', seed, index));
    const t = (annotation) => (lang === 'ts' ? annotation : '');
    const count = r.range(2, 4);
    const parts = [];
    const names = [];
    for (let i = 0; i < count; i++) {
        const fragment = r.pick(FRAGMENTS);
        names.push(fragment.name);
        // Each fragment's random choices come from a stream of their own, so JS and TS agree.
        parts.push(`{\n${fragment(new Random(hash('fragment', seed, index, i)), t)}\n}`);
    }
    // Module-scope bindings, annotated in TypeScript, which the case then stores other types in
    // through casts: erasure must leave them ordinary JavaScript bindings.
    let top = '';
    if (r.chance(0.35)) {
        const m = `m${index}_`;
        const value = r.pick(['\"str\"', '{ k: 1 }', '2n', 'null', '[1, 2]']);
        top = `let ${m}n${t(': number')} = ${r.pick(NUMBERS.slice(0, 8))};
const ${m}c${t(': number')} = ${value}${t(' as any')};
const ${m}list${t(': number[]')} = [1, 2];
class ${m}Box { v${t(': number')} = 0; }`;
        parts.push(`{
${m}n = ${value}${t(' as any')};
(${m}list${t(' as any[]')}).push(${value});
const box = new ${m}Box();
(box${t(' as any')}).v = ${value};
print(typeof ${m}n, ${m}n, typeof ${m}c, ${m}list, box.v, ${m}n === ${m}c);
}`);
        names.push('moduleLies');
    }
    return { code: parts.join('\n'), names, top };
}

// Cases come in pairs, the JavaScript then the TypeScript form of one program.
export const size = () => Infinity;

export function make(index, seed) {
    const lang = index % 2 === 0 ? 'js' : 'ts';
    const program = Math.floor(index / 2);
    const { code, names, top } = generate(seed, program, lang);
    return {
        id: `grammar:${index}`, suite: lang === 'ts' ? 'grammar-ts' : 'grammar-js', lang, code, top,
        tags: { fragments: names.join('+') },
    };
}

// Exponentiation is implementation-approximated (ECMA-262 6.1.6.1.3, Number::exponentiate): an
// engine may answer either neighbour of the exact power. The arithmetic fragment's "**" checkpoint
// ("**" result comparison imul sum) is the one line compared with a tolerance: its result within one
// unit in the last place of the oracle's, every other token exactly. V8 rounds 7 ** 255 and
// 2 ** -2.25 correctly, Tinyscript's fdlibm pow one ulp off.
const f64 = new Float64Array(1), u64 = new BigUint64Array(f64.buffer);
const ordered = (x) => { f64[0] = x; const bits = u64[0]; return bits >> 63n ? -(bits & 0x7fffffffffffffffn) : bits; };
export function same(expected, actual) {
    if (!expected.startsWith('"**" ') || !actual.startsWith('"**" ')) return false;
    const [, want, ...wantRest] = expected.split(' '), [, got, ...gotRest] = actual.split(' ');
    if (wantRest.join(' ') !== gotRest.join(' ')) return false;
    const x = Number(want), y = Number(got);
    if (!Number.isFinite(x) || !Number.isFinite(y) || want === '-0' || got === '-0') return false;
    const ulps = ordered(x) - ordered(y);
    return ulps === 1n || ulps === -1n;
}
