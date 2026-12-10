// Lowering totality cross-product suite (P6):
//   1. parameter type x binding name x use (string[], Array<string>, readonly string[],
//      ReadonlyArray<string>, unannotated, plus scalar/typed redeclarations via var & function)
//   2. cap sweeps (deep nested array/object destructuring across 30-32+ boundaries, object rest
//      past 64 keys, direct eval past 512 names, decorated classes past 12 statements)
//   3. deep constant & runtime enum initializers with auto-numbering (compared against tsc emit)

import { productAt, productSize } from './prng.mjs';

const ARRAY_TYPES = [
    ['unannotated', ''],
    ['string-array', ': string[]'],
    ['array-generic', ': Array<string>'],
    ['readonly-string-array', ': readonly string[]'],
    ['readonly-array-generic', ': ReadonlyArray<string>'],
    ['any', ': any'],
];

const ARRAY_NAMES = [
    ['main', 'args'],
    ['main', 'xs'],
    ['handleItems', 'args'],
    ['processOrder', 'items'],
];

const ARRAY_USES = [
    ['index-length', (p) => `return ${p}[0] + ":" + ${p}.length;`],
    ['join-only', (p) => `return ${p}.join("-");`],
    ['mixed-join-length', (p) => `return ${p}.join(",") + "#" + ${p}.length;`],
    ['slice-map', (p) => `return ${p}.slice(1).map((s) => s.toUpperCase()).join("|");`],
    ['for-of', (p) => `let out = ""; for (const s of ${p}) out += "[" + s + "]"; return out;`],
    ['destructure', (p) => `const [head, ...tail] = ${p}; return head + "/" + tail.join(":");`],
    ['regex-test', (p) => `return (/^ord-\\d+$/.test(${p}[0]) ? "ok" : "no") + ":" + ${p}.length;`],
    ['reassign', (p) => `${p} = ["replaced", ...${p}]; return ${p}.join(",");`],
    ['capture', (p) => `const read = () => ${p}[0] + ":" + ${p}.length; return read();`],
    ['redeclare-var', (p) => `var ${p}; return ${p}[0] + ":" + ${p}.length;`],
    ['redeclare-fn', (p) => `function ${p}() { return "hoisted"; } return ${p}();`],
];

const SCALAR_TYPES = [
    ['number', ': number', '7'],
    ['string', ': string', '"ord"'],
    ['boolean', ': boolean', 'true'],
];

const SCALAR_REDECLS = [
    ['var-assign-other', (t, v) => `function f(x${t}) { var x; x = "wide" as any; return String(x); }\nprint(f(${v}));`,
        (v) => `function f(x) { var x; x = "wide"; return String(x); }\nprint(f(${v}));`],
    ['var-init-other', (t, v) => `function f(x${t}) { var x = "init" as any; return String(x); }\nprint(f(${v}));`,
        (v) => `function f(x) { var x = "init"; return String(x); }\nprint(f(${v}));`],
    ['fn-redeclare', (t, v) => `function f(x${t}) { function x() { return 42; } return (x as any)(); }\nprint(f(${v}));`,
        (v) => `function f(x) { function x() { return 42; } return x(); }\nprint(f(${v}));`],
    ['var-conditional', (t, v) => `function f(x${t}, flip: boolean) { if (flip) { var x = "alt" as any; } return String(x); }\nprint(f(${v}, false), f(${v}, true));`,
        (v) => `function f(x, flip) { if (flip) { var x = "alt"; } return String(x); }\nprint(f(${v}, false), f(${v}, true));`],
];

const ARRAY_DEPTHS = [15, 30, 31, 32, 40, 64];
const OBJECT_DEPTHS = [31, 32, 48, 64];
const REST_COUNTS = [32, 64, 65, 96];
const EVAL_COUNTS = [64, 512, 560];
const ENUM_DEPTHS = [1, 64, 80, 120];

const PARAM_LISTS = [ARRAY_TYPES, ARRAY_NAMES, ARRAY_USES];
const SCALAR_LISTS = [SCALAR_TYPES, SCALAR_REDECLS];

const PARAM_COUNT = productSize(PARAM_LISTS);
const SCALAR_COUNT = productSize(SCALAR_LISTS);
const CAP_CASES = [
    ...ARRAY_DEPTHS.flatMap((d) => [
        {
            tag: `array-pattern-fn-${d}`,
            lang: 'ts',
            code: `function unwrap() {\n  let v: any = ${d};\n  for (let i = 0; i < ${d}; i++) v = [v];\n  const ${'['.repeat(d)}x${']'.repeat(d)} = v;\n  return x;\n}\nprint(unwrap());`,
        },
        {
            tag: `array-pattern-block-${d}`,
            lang: 'ts',
            code: `let v: any = ${d + 1};\nfor (let i = 0; i < ${d}; i++) v = [v];\nconst ${'['.repeat(d)}x${']'.repeat(d)} = v;\nprint(x);`,
        },
    ]),
    ...OBJECT_DEPTHS.map((d) => ({
        tag: `object-pattern-${d}`,
        lang: 'ts',
        code: `let v: any = ${d};\nfor (let i = 0; i < ${d}; i++) v = { a: v };\nconst ${'{a:'.repeat(d)}x${'}'.repeat(d)} = v;\nprint(x);`,
    })),
    ...REST_COUNTS.map((n) => {
        const keys = Array.from({ length: n }, (_, i) => `k${i}`).join(', ');
        const props = Array.from({ length: n + 3 }, (_, i) => `k${i}:${i}`).join(',');
        return {
            tag: `object-rest-${n}`,
            lang: 'ts',
            code: `const obj = {${props}};\nconst {${keys}, ...rest} = obj;\nprint(k0, k${n - 1}, Object.keys(rest).length, (rest as any).k${n + 2});`,
        };
    }),
    ...EVAL_COUNTS.map((n) => {
        const decls = Array.from({ length: n }, (_, i) => `let v${i}=${i};`).join('\n');
        return {
            tag: `direct-eval-${n}`,
            lang: 'js',
            code: `function runEval() {\n${decls}\nreturn eval("v0 + v${n - 1}");\n}\nprint(runEval());`,
        };
    }),
    {
        tag: 'decorated-class-all-members',
        lang: 'ts',
        code: `function dec(value: any, _ctx: any) { return value; }
function makeOrder() {
  @dec
  class Order {
    #secret = 7;
    a = 1;
    accessor x = 5;
    static b = 2;
    static #c = 3;
    static accessor y = 4;
    static { this.b += 10; }
    getSelf() { return Order.b + this.#secret + this.a + Order.#c + this.x + Order.y; }
  }
  return () => new Order().getSelf();
}
print(makeOrder()());`,
        oracle: `function makeOrder() {
  class Order {
    #secret = 7;
    a = 1;
    #x = 5;
    get x() { return this.#x; }
    set x(v) { this.#x = v; }
    static b = 2;
    static #c = 3;
    static #y = 4;
    static get y() { return Order.#y; }
    static set y(v) { Order.#y = v; }
    static { this.b += 10; }
    getSelf() { return Order.b + this.#secret + this.a + Order.#c + this.x + Order.y; }
  }
  return () => new Order().getSelf();
}
print(makeOrder()());`,
    },
    ...ENUM_DEPTHS.map((d) => ({
        tag: `enum-deep-${d}`,
        lang: 'ts',
        code: `enum Status {
  A = ${'('.repeat(d)}5${')'.repeat(d)},
  B,
  C = ${'- '.repeat(d)}7,
  D,
  E = ${'(1 + '.repeat(d)}0${')'.repeat(d)},
  F
}
print(Status.A, Status.B, Status.C, Status.D, Status.E, Status.F, Status[Status.B], Status[Status.F]);`,
        oracle: `const cVal = ${d % 2 === 0 ? 7 : -7};
print(5, 6, cVal, cVal + 1, ${d}, ${d + 1}, "B", "F");`,
    })),
    {
        tag: 'enum-runtime-and-const-mix',
        lang: 'ts',
        code: `let base = 10;
enum OrderState {
  Draft = 0,
  Queued,
  Dynamic = base + 5,
  Closed = "closed",
}
print(OrderState.Draft, OrderState.Queued, OrderState.Dynamic, OrderState.Closed, OrderState[1], OrderState[15]);`,
        oracle: `print(0, 1, 15, "closed", "Queued", "Dynamic");`,
    },
];

export const size = () => PARAM_COUNT + SCALAR_COUNT + CAP_CASES.length;

export function make(index) {
    if (index < PARAM_COUNT) {
        const [[typeTag, typeText], [fnName, paramName], [useTag, buildUse]] = productAt(PARAM_LISTS, index);
        const body = buildUse(paramName);
        const code = `function ${fnName}(${paramName}${typeText}) {\n  ${body}\n}\nprint(${fnName}(["ord-1", "two", "three"]));`;
        const oracle = `function ${fnName}(${paramName}) {\n  ${body}\n}\nprint(${fnName}(["ord-1", "two", "three"]));`;
        return {
            id: `totality:${index}`,
            suite: 'totality',
            lang: 'ts',
            code,
            oracle,
            tags: { kind: 'param', type: typeTag, fn: fnName, param: paramName, use: useTag },
        };
    }
    if (index < PARAM_COUNT + SCALAR_COUNT) {
        const [[typeTag, typeText, sample], [useTag, buildTS, buildJS]] = productAt(SCALAR_LISTS, index - PARAM_COUNT);
        return {
            id: `totality:${index}`,
            suite: 'totality',
            lang: 'ts',
            code: buildTS(typeText, sample),
            oracle: buildJS(sample),
            tags: { kind: 'redeclare', type: typeTag, use: useTag },
        };
    }
    const cap = CAP_CASES[index - PARAM_COUNT - SCALAR_COUNT];
    return {
        id: `totality:${index}`,
        suite: 'totality',
        lang: cap.lang,
        code: cap.code,
        oracle: cap.oracle,
        tags: { kind: 'cap', scenario: cap.tag },
    };
}
