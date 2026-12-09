// TypeScript parity: programs that lean on what Tinyscript specializes from types (object shapes
// from interfaces, unboxed number locals, primitive aliases, readonly arrays, generic Map, Set and
// typed array annotations, small helpers it may inline, enums, parameter properties, discriminated
// unions), each as TypeScript and as JavaScript, run warm and then broken at run time by a value
// the types forbid, smuggled in through `as any`. ECMA-262 decides the output: erasure must leave
// the TypeScript program the JavaScript one, on the bytecode and on the --target wasm backend.
//
// Node.js runs the JavaScript form of a case as the oracle of both forms: for most scenarios that is
// the TypeScript form with its types stripped; enums and parameter properties, which Node.js's type
// stripping refuses, are lowered as tsc 5.9 (target ES2022) emits them, and that text is the case's
// `oracle` code for the TypeScript form.

import { productAt, productSize } from './prng.mjs';

// Values a type forbids, put in where the program said number (or the scenario's type).
const LIES = [
    ['honest', null],
    ['string', '"7"'],
    ['undefined', 'undefined'],
    ['null', 'null'],
    ['object', '{ valueOf() { return 4; } }'],
    ['bigint', '5n'],
    ['negative-zero', '-0'],
    ['nan', 'NaN'],
    ['double', '2.5'],
    ['big-int32', '2147483647'],
];
// When the lie arrives: before the loop has run (cold) or after 40 warm turns.
const WHEN = [['cold', 0], ['warm', 40]];
const LANGS = ['ts', 'js'];

// Scenarios: (s) => code, or { ts, js } when the JavaScript form is not the TypeScript form
// stripped. s.t(annotation) is the annotation in TypeScript; s.lie the forbidden value as the
// language writes it (`(V as any)` in TypeScript); s.at the turn it arrives at; s.honest whether
// there is none (then the lie is the honest value the scenario names).
const SCENARIOS = [
    ['shape-loop', (s) => `${s.t('interface Line { sku: string; qty: number; price: number }\n')}const lines${s.t(': Line[]')} = [];
for (let i = 0; i < 50; i++) lines.push({ sku: "s" + i, qty: i % 3, price: 1.25 * i });
let total${s.t(': number')} = 0;
for (let i = 0; i < 50; i++) {
  const line = lines[i];
  if (i === ${s.at}) line.qty = ${s.lie(1)};
  total += line.qty * line.price;
  line.price += 1;
}
const odd = lines[${s.at}];
print(total, typeof odd.qty, odd.qty, odd.price, Object.keys(odd));`],

    ['unboxed-local', (s) => `let acc${s.t(': number')} = 0;
let min${s.t(': number')} = Infinity;
for (let i${s.t(': number')} = 0; i < 50; i++) {
  if (i === ${s.at}) acc = ${s.lie(0)};
  acc = acc + i;
  min = Math.min(min, acc);
}
const half${s.t(': number')} = acc / 2;
print(acc, typeof acc, half, min, acc | 0, -acc, acc > 100, \`\${acc}\`);`],

    ['alias', (s) => `${s.t('type Cents = number;\ntype Label = string;\n')}function add(a${s.t(': Cents')}, b${s.t(': Cents')})${s.t(': Cents')} { return a + b; }
function label(c${s.t(': Cents')})${s.t(': Label')} { return "$" + (c / 100).toFixed(2); }
let sum${s.t(': Cents')} = 0;
const seen${s.t(': Label[]')} = [];
for (let i = 0; i < 50; i++) {
  const amount${s.t(': Cents')} = i === ${s.at} ? ${s.lie(250)} : 100 * i;
  sum = add(sum, amount);
  if (i === ${s.at} || i === 49) { try { seen.push(label(amount)); } catch (e) { seen.push("label " + (e${s.t(' as Error')}).name); } }
}
print(sum, typeof sum, seen);`],

    ['readonly-array', (s) => `const xs${s.t(': readonly number[]')} = Array.from({ length: 50 }, (_, i) => i);
const ys${s.t(': ReadonlyArray<number>')} = xs.slice(0, 5);
(xs${s.t(' as number[]')})[${s.at}] = ${s.lie(3)};
let best${s.t(': number')} = -Infinity, count${s.t(': number')} = 0;
for (const x of xs) { if (x > best) best = x; count += x === x ? 1 : 0; }
let reduced${s.t(': unknown')};
try { reduced = xs.reduce((a, b) => a + b, 0); } catch (e) { reduced = "reduce " + (e${s.t(' as Error')}).name; }
(ys${s.t(' as number[]')}).push(${s.lie(9)});
print(best, count, reduced, xs.indexOf(${s.lie(3)}), xs.includes(${s.lie(3)}), ys, Object.isFrozen(xs));`],

    ['generic-map', (s) => `const stock${s.t(' = new Map<string, number>()')}${s.ts ? '' : ' = new Map()'};
const seen${s.t(': Set<number>')} = new Set${s.t('<number>')}();
for (let i = 0; i < 50; i++) {
  const value${s.t(': number')} = i === ${s.at} ? ${s.lie(1)} : i;
  stock.set("k" + (i % 7), (stock.get("k" + (i % 7)) ?? 0) + 1);
  stock.set("v" + i, value);
  seen.add(value);
}
let sum${s.t(': number')} = 0;
for (const [, v] of stock) { try { sum += v; } catch (e) { sum = -1; } }
print(stock.size, seen.size, seen.has(${s.lie(1)}), typeof stock.get("v${s.at}"), sum);`],

    ['typed-array', (s) => `const f${s.t(': Float64Array')} = new Float64Array(50);
const u${s.t(': Uint8ClampedArray')} = new Uint8ClampedArray(50);
const n${s.t(': Int32Array')} = new Int32Array(50);
for (let i = 0; i < 50; i++) {
  const value${s.t(': number')} = i === ${s.at} ? ${s.lie(300.5)} : i * 6.5;
  try { f[i] = value; u[i] = value; n[i] = value; } catch (e) { print("store", i, (e${s.t(' as Error')}).name); }
}
let sum${s.t(': number')} = 0;
for (let i = 0; i < 50; i++) sum += f[i] + u[i] + n[i];
print(f[${s.at}], u[${s.at}], n[${s.at}], sum);`],

    ['inline-helpers', (s) => `const square = (v${s.t(': number')})${s.t(': number')} => v * v;
const first = (text${s.t(': string')})${s.t(': string')} => text.charAt(0).toUpperCase() + text.slice(1);
function at(list${s.t(': number[]')}, i${s.t(': number')})${s.t(': number')} { return list[i]; }
const list${s.t(': number[]')} = [1, 2, 3];
let acc${s.t(': number')} = 0;
const out${s.t(': string[]')} = [];
for (let i = 0; i < 50; i++) {
  const v${s.t(': number')} = i === ${s.at} ? ${s.lie(2)} : i % 4;
  try { acc += square(v) + at(list, v); } catch (e) { out.push("square " + (e${s.t(' as Error')}).name); }
  if (i === ${s.at}) { try { out.push(first(${s.ts ? `${s.lie('"word"')} as unknown as string` : s.lie('"word"')})); } catch (e) { out.push("first " + (e${s.t(' as Error')}).name); } }
}
print(acc, out);`],

    ['narrowing', (s) => `${s.t('type Paid = { type: "paid"; amount: number };\ntype Refund = { type: "refund"; reason: string; amount: number };\ntype Event = Paid | Refund;\n')}const events${s.t(': Event[]')} = [];
for (let i = 0; i < 50; i++) events.push(i % 2 ? { type: "paid", amount: i } : { type: "refund", reason: "r" + i, amount: -i });
events[${s.at}] = ${s.ts ? `{ amount: ${s.lie(5)}, type: "paid", extra: 1 } as any` : `{ amount: ${s.lie(5)}, type: "paid", extra: 1 }`};
let net${s.t(': number')} = 0;
const reasons${s.t(': string[]')} = [];
for (const event of events) {
  switch (event.type) {
    case "paid": net += event.amount; break;
    case "refund": net += event.amount; reasons.push(event.reason); break;
  }
}
print(net, typeof net, reasons.length, reasons[0]);`],

    ['enum', (s) => ({
        ts: `enum Status { Draft, Paid = 5, Shipped, Lost = Paid * 10 }
enum Kind { Retail = "retail", Bulk = "bulk" }
const enum Fee { Base = 3, Rush = Base * 2 }
let counts${s.t(': number[]')} = [0, 0, 0];
for (let i = 0; i < 50; i++) {
  const status${s.t(': Status')} = i === ${s.at} ? ${s.lie('Status.Shipped')} : (i % 3 === 0 ? Status.Draft : i % 3 === 1 ? Status.Paid : Status.Shipped);
  switch (status) { case Status.Draft: counts[0]++; break; case Status.Paid: counts[1]++; break; default: counts[2]++; }
}
const kind${s.t(': Kind')} = ${s.honest ? 'Kind.Bulk' : `${s.lie('"bulk"')} as unknown as Kind`};
print(counts, Status[6], Status.Lost, Status[Status.Paid], Kind.Bulk, Object.keys(Kind), kind === Kind.Bulk, Fee.Rush + Fee.Base, Object.keys(Status));`,
        js: `var Status;
(function (Status) {
    Status[Status["Draft"] = 0] = "Draft";
    Status[Status["Paid"] = 5] = "Paid";
    Status[Status["Shipped"] = 6] = "Shipped";
    Status[Status["Lost"] = 50] = "Lost";
})(Status || (Status = {}));
var Kind;
(function (Kind) {
    Kind["Retail"] = "retail";
    Kind["Bulk"] = "bulk";
})(Kind || (Kind = {}));
let counts = [0, 0, 0];
for (let i = 0; i < 50; i++) {
  const status = i === ${s.at} ? ${s.lie('Status.Shipped')} : (i % 3 === 0 ? Status.Draft : i % 3 === 1 ? Status.Paid : Status.Shipped);
  switch (status) { case Status.Draft: counts[0]++; break; case Status.Paid: counts[1]++; break; default: counts[2]++; }
}
const kind = ${s.honest ? 'Kind.Bulk' : s.lie('"bulk"')};
print(counts, Status[6], Status.Lost, Status[Status.Paid], Kind.Bulk, Object.keys(Kind), kind === Kind.Bulk, 6 /* Fee.Rush */ + 3 /* Fee.Base */, Object.keys(Status));`,
    })],

    ['parameter-properties', (s) => ({
        ts: `class Account {
  kind${s.t(': string')} = "account";
  constructor(public owner${s.t(': string')}, private readonly balance${s.t(': number')}, protected limit${s.t(': number')} = 10) {}
  spend(n${s.t(': number')})${s.t(': number')} { return this.balance - n + this.limit; }
}
class Savings extends Account {
  rate = 2;
  constructor(owner${s.t(': string')}, public bonus${s.t(': number')}) { super(owner, bonus * 2); }
}
let total${s.t(': number')} = 0;
let last${s.t(': Account | undefined')};
for (let i = 0; i < 50; i++) {
  last = i % 2 ? new Account("o" + i, i === ${s.at} ? ${s.lie(1)} : i) : new Savings("s" + i, i === ${s.at} ? ${s.lie(1)} : i);
  total += last.spend(1);
}
const shown = new Savings("z", ${s.lie(3)});
print(total, Object.keys(last${s.t('!')}), Object.keys(shown), Object.values(shown));`,
        js: `class Account {
  owner;
  balance;
  limit;
  kind = "account";
  constructor(owner, balance, limit = 10) {
    this.owner = owner;
    this.balance = balance;
    this.limit = limit;
  }
  spend(n) { return this.balance - n + this.limit; }
}
class Savings extends Account {
  bonus;
  rate = 2;
  constructor(owner, bonus) { super(owner, bonus * 2); this.bonus = bonus; }
}
let total = 0;
let last;
for (let i = 0; i < 50; i++) {
  last = i % 2 ? new Account("o" + i, i === ${s.at} ? ${s.lie(1)} : i) : new Savings("s" + i, i === ${s.at} ? ${s.lie(1)} : i);
  total += last.spend(1);
}
const shown = new Savings("z", ${s.lie(3)});
print(total, Object.keys(last), Object.keys(shown), Object.values(shown));`,
    })],

    ['class-fields-typed', (s) => `class Cart {
  items${s.t(': number[]')} = [];
  count${s.t(': number')} = 0;
  total${s.t(': number')} = 0;
  add(price${s.t(': number')})${s.t(': void')} { this.items.push(price); this.count++; this.total += price; }
}
const cart = new Cart();
for (let i = 0; i < 50; i++) cart.add(i === ${s.at} ? ${s.lie(4)} : i);
(cart${s.t(' as any')}).count = ${s.lie(50)};
print(cart.total, typeof cart.total, cart.count, cart.items.length, cart.items[${s.at}]);`],
];

// A case's code in its language, and the oracle's code when that is not the same.
function form(scenario, [, value], [, at], lang) {
    const ts = lang === 'ts';
    const s = {
        ts, at, honest: value === null,
        t: (annotation) => (ts ? annotation : ''),
        // The value at the lie's place: the honest one when the case has no lie.
        lie: (honestValue) => (value === null ? String(honestValue) : ts ? `(${value} as any)` : `(${value})`),
    };
    const made = scenario(s);
    if (typeof made === 'string') return { code: made };
    // The JavaScript form is the TypeScript form's emit: the TypeScript case's oracle too.
    const js = made.js;
    return ts ? { code: made.ts, oracle: js } : { code: js };
}

const LISTS = [SCENARIOS, LIES, WHEN, LANGS];
export const size = () => productSize(LISTS);

export function make(index) {
    const [[scenario, build], lie, when, lang] = productAt(LISTS, index);
    const { code, oracle } = form(build, lie, when, lang);
    return {
        id: `ts:${index}`, suite: lang === 'ts' ? 'ts-parity' : 'ts-parity-js', lang, code, oracle,
        tags: { scenario, lie: lie[0], when: when[0], lang },
    };
}
