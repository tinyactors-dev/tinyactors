#!/bin/sh
set -eu
binary=$1
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM
# Two images with the same functions and code; their throw-site positions (their files' names,
# lines and columns) may differ.
same_code() {
    "$binary" disassemble "$1" > "$scratch/first.code"
    "$binary" disassemble "$2" > "$scratch/second.code"
    cmp "$scratch/first.code" "$scratch/second.code"
}
# Two images with the same functions and imports, whatever their code: each lowering may choose its own.
same_functions() {
    "$binary" disassemble "$1" | grep "^func" > "$scratch/first.code"
    "$binary" disassemble "$2" | grep "^func" > "$scratch/second.code"
    cmp "$scratch/first.code" "$scratch/second.code"
}

test "$("$binary" run examples/cli -- hello world)" = 'hello world'
"$binary" compile -g --entrypoint index.ts --out "$scratch/build/" examples/cli
test "$("$binary" run "$scratch/build/index.wasm" -- hello world)" = 'hello world'
"$binary" disassemble "$scratch/build/index.wasm" > "$scratch/assembly"
grep -q 'func 0 log_arguments' "$scratch/assembly"
grep -q 'func 1 main' "$scratch/assembly"
grep -q 'call 0' "$scratch/assembly"
# Later functions can introduce imports after an earlier forward call.
# Cross the one-byte LEB boundary and exercise both branches of the linker.
{
    echo 'export function main() { return last(6); }'
    number=0
    while test "$number" -lt 128; do
        echo "function filler$number() { return $number; }"
        number=$((number + 1))
    done
    echo 'function last(n) { console.log("linked"); return n + 4; }'
} > "$scratch/forward.js"
"$binary" compile -g --out "$scratch/build/" "$scratch/forward.js"
test "$("$binary" run "$scratch/build/forward.wasm")" = 'linked
10'
"$binary" compile --out "$scratch/build/" bench/scalar.js
"$binary" disassemble "$scratch/build/scalar.wasm" > "$scratch/pure"
test "$(grep '^func ' "$scratch/pure")" = 'func 0 main'
# Keywords end at identifier boundaries in both generated parsers.
cat > "$scratch/words.js" <<'JS'
export function main() {
    const letters = new Set("abc");
    const constant = new Set(letters);
    let returning = constant.size;
    returning++;
    return returning;
}
JS
cp "$scratch/words.js" "$scratch/words.ts"
test "$("$binary" run "$scratch/words.js")" = 4
test "$("$binary" run "$scratch/words.ts")" = 4
test "$("$binary" run tests/conversions.js)" = 0
# A compile that runs out of its workspace or image buffer compiles again with it doubled, up to
# --max-memory (bytes, or K, M or G) or the machine's memory.
test "$("$binary" run --max-memory 64M tests/conversions.js)" = 0
if "$binary" run --max-memory 12X tests/conversions.js 2> /dev/null; then exit 1; fi
test "$("$binary" run tests/tree-patterns.ts)" = 0
test "$("$binary" run tests/tree-visitors.ts)" = 0
test "$("$binary" run tests/top-level-statements.js)" = 0
test "$("$binary" run tests/for-in.js)" = 0
test "$("$binary" run tests/spread-slots.js)" = '60 [[4,1],[4,2],[4,3]] 16'
test "$("$binary" run tests/captured-parameters.js)" = '"7:42:true:5:true 5"'
test "$("$binary" run tests/slot-reuse.js)" = '1176 1,2,declined 3,30,4,40 12'
# A block's let, const, class and catch slots are reused after the block: 400 sibling blocks fit one frame.
{ echo 'function pick(t) { let a = 0;'; i=0; while [ $i -lt 400 ]; do echo "if (t === $i) { const x$i = { k: t }; a += x$i.k; }"; i=$((i + 1)); done
  echo 'return a; }'; echo 'console.log(pick(7), pick(399));'; } > "$scratch/blocks.js"
test "$("$binary" run "$scratch/blocks.js")" = '7 399'
# A class's private names take their cells' slots back when the class ends, and a module's slots
# are the next module's once it ran: 60 classes of five private fields in one module, and two
# modules of 30 such classes each, fit the start function's frame.
classes() { i=0; while [ $i -lt "$1" ]; do echo "export class $2$i { #a = 1; #b = 2; #c = 3; #d = 4; #e = $i; total() { return this.#a + this.#b + this.#c + this.#d + this.#e; } }"; i=$((i + 1)); done; }
{ classes 60 Order; echo 'export function main() { return new Order0().total() + new Order59().total(); }'; } > "$scratch/private-names.js"
test "$("$binary" run "$scratch/private-names.js")" = 79
mkdir -p "$scratch/module-slots"
classes 30 Order > "$scratch/module-slots/orders.js"
classes 30 Payment > "$scratch/module-slots/payments.js"
printf "import { Order29 } from './orders.js';\nimport { Payment29 } from './payments.js';\nexport function main() { return new Order29().total() + new Payment29().total(); }\n" > "$scratch/module-slots/index.js"
test "$("$binary" run "$scratch/module-slots/index.js")" = 78
# A function past its 256 frame locals is refused as a LIMIT that names them, not as an unlowered construct.
{ echo 'function sum(t) {'; i=0; while [ $i -lt 300 ]; do echo "const x$i = t + $i;"; i=$((i + 1)); done
  echo 'return x0 + x299; }'; echo 'console.log(sum(1));'; } > "$scratch/locals.js"
"$binary" run "$scratch/locals.js" 2>&1 | grep -q 'a function needs more than 256 locals'
# An overload signature inside a function is erased, as one at a module's top is.
printf 'export function main() {\n    function local(p: unknown): any;\n    function local(p: any) { return p; }\n    return local(3) - 3;\n}\n' > "$scratch/local-overload.ts"
test "$("$binary" run "$scratch/local-overload.ts")" = 0
# x as T binds as a relational operator, and a tighter operator after it takes the assertion as its left
# operand: 1 + 2 as T * 3 is (1 + 2) * 3, each grouping as tsc emits it.
printf 'const x = 2, a = 1, b = 2, c = 3;\nconsole.log(x as number * 3, a * b as number + c, a - b as number - c, a ** b as number * c, a < b as boolean, (a + b as number) * c, 1 === 3 as number - 2, 1 + 2 as number * 3, a ** b as number ** c, a << b as number + c, a + b satisfies number * c, a as number & b, a && b as any);\n' > "$scratch/assertion-grouping.ts"
test "$("$binary" run --script "$scratch/assertion-grouping.ts")" = '6 5 -4 3 true 9 true 9 1 7 9 1 2'
# What TypeScript's type parser takes for the type and then rejects is a syntax error, not an operator:
# & or | the type cannot use, and < or << after a type's name (its type arguments).
for invalid in 'a as number & -b' 'a satisfies number | -b' 'a as Foo << 2' 'a as Foo < b'; do
    printf 'type Foo = any;\nconst a = 1, b = 2;\nconsole.log(%s);\n' "$invalid" > "$scratch/assertion-invalid.ts"
    if "$binary" run --script "$scratch/assertion-invalid.ts" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q 'syntax error: \(a type expected\|type arguments expected\)' "$scratch/error"
done
# A program of more than 256 sources compiles: the CLI's source list grows as the compiler asks.
mkdir -p "$scratch/many-sources"
i=1; while [ $i -le 300 ]; do echo "export const v$i = $i;" > "$scratch/many-sources/m$i.js"; i=$((i + 1)); done
{ i=1; while [ $i -le 300 ]; do echo "import { v$i } from './m$i.js';"; i=$((i + 1)); done
  printf 'console.log(v1 + v150 + v300);\n'; } > "$scratch/many-sources/main.js"
test "$("$binary" run "$scratch/many-sources/main.js")" = 451
# Temporaries come back after each statement: 100 blocks of a const new Set([...]) in one function,
# and a module of 120 statements and declarations each making a Set, fit in 256 locals.
{ echo 'function many() { let n = 0;'; for i in $(seq 100); do echo "{ const s = new Set([$i, 0]); n += s.size; }"; done; echo 'return n; }'
  for i in $(seq 60); do echo "console.log(new Set([$i, 0]).size);"; echo "const s$i = new Set([$i, $i]).size;"; done
  echo 'console.log(many(), s60);'; } > "$scratch/temporaries.js"
test "$("$binary" run "$scratch/temporaries.js" | tail -1)" = '200 1'
test "$("$binary" run "$scratch/temporaries.js" | grep -c '^2$')" = 60
test "$("$binary" run tests/call-depth.js)" = '64 3500 true Maximum call stack size exceeded 100 1001 1200,1200,1200'
test "$("$binary" run tests/language-core.js)" = 0
test "$("$binary" run tests/tree-statements.js)" = 0
test "$("$binary" run tests/tree-for.js)" = 0
test "$("$binary" run tests/tree-assignment.js)" = 0
test "$("$binary" run tests/tree-templates.js)" = 0
test "$("$binary" run tests/tree-function-values.js)" = 0
test "$("$binary" run tests/tree-optional-parameters.ts)" = 0
test "$("$binary" run tests/tree-generators.js)" = 0
test "$("$binary" run tests/tree-captured-vars.js)" = 0
test "$("$binary" run tests/tree-block-functions.js)" = 0
# A block's captured lexical bindings have cells from its entry: a closure may name one declared after it.
test "$("$binary" run tests/block-cells.js)" = 'ticket 7
o1 charged 32 o2 empty
o3 ReferenceError attempt 1,attempt 2,attempt 3 13 card via acquirer manual'
test "$("$binary" run tests/tree-generator-delegation.js)" = 0
test "$("$binary" run tests/tree-arguments.js)" = 0
test "$("$binary" run tests/tree-new-target.js)" = 0
test "$("$binary" run tests/tree-arrow-this.js)" = 0
test "$("$binary" run tests/tree-calls.js)" = 0
test "$("$binary" run tests/tree-objects.js)" = 0
test "$("$binary" run tests/tree-erasure.ts)" = 0
test "$("$binary" run tests/tree-regex.js)" = 0
test "$("$binary" run tests/tree-relations.js)" = 0
test "$("$binary" run tests/tree-switch.js)" = 0
test "$("$binary" run tests/tree-asi.js)" = 0
test "$("$binary" run tests/tree-catch.js)" = 0
test "$("$binary" run tests/tree-exits.js)" = 0
test "$("$binary" run tests/tree-exits-of.js)" = 0
test "$("$binary" run tests/tree-return-widen.ts)" = 0
test "$("$binary" run tests/tree-types.ts)" = 0
test "$("$binary" run tests/tree-for-iteration.js)" = 0
test "$("$binary" run tests/tree-redeclare.js)" = 0
# Early errors of statements: each a syntax error with its message.
early_error() {
    printf '%s\n' "$1" > "$scratch/early.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/early.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "syntax error: $2" "$scratch/error"
}
early_error 'export function main() { let a = 1 let b = 2; return a + b; }' 'missing semicolon'
early_error 'export function main() { L: { break M; } return 0; }' 'undefined label'
early_error 'export function main() { break; }' 'break outside a loop or switch'
early_error 'export function main() { with ({}) {} return 0; }' 'Strict mode code may not include a with statement'
early_error 'export function main() { L: { for (;;) { continue L; } } return 0; }' 'continue to a label that names no loop'
early_error 'export function main() { const a; return 0; }' 'missing initializer in const declaration'
early_error 'export function main() { { let x = 1; { var x = 2; } } return 0; }' 'a var redeclares a lexical name'
early_error 'export function main() { for (let x in {}) { var x; } return 0; }' 'a var redeclares a lexical name'
early_error 'export function main() { for (const [x, x] of []) ; return 0; }' 'a lexical name declared again'
early_error 'export function main() { try {} catch ([e]) { var e; } return 0; }' 'a var redeclares a lexical name'
early_error 'export function main() { { function g() {} function g() {} } return 0; }' 'a lexical name declared again'
early_error 'export function main() { for (this of []) ; return 0; }' 'invalid assignment target'
early_error 'export function main() { let x, y; for ([(x, y)] of []) ; return 0; }' 'invalid assignment target'
early_error 'export function main() { for (let x = 1 of []) ; return 0; }' 'a for-in or for-of head may not have an initializer'
early_error 'export function main() { let x; for (x of [], []) ; return 0; }' 'a comma expression after of'
early_error 'export function main() { for (const x of []) let z = 1; return 0; }' 'a declaration as the body of a loop, an if or a label'
early_error 'export function main() { if (0) ; else function f() {} return 0; }' 'a declaration as the body of a loop, an if or a label'
early_error 'class C { static { (class { [argument\u0073]() {} }); } } export function main() { return 0; }' 'arguments in a class field initializer or static block'
# A let redeclared by a var in a block of a script's top level (no function to hoist it to).
printf '{ let f; var f; }\n' > "$scratch/redeclared.js"
if "$binary" run --script "$scratch/redeclared.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: a var redeclares a lexical name' "$scratch/error"
# A var a catch parameter of its name shadows writes the parameter (Annex B.3.4).
cat > "$scratch/caught.js" <<'JS'
export function main() {
    let r = "";
    try { throw "ex"; } catch (e) { r += e; for (var e in { pn: 1 }) r += e; var e = "in"; r += e; }
    return r + String(e);
}
JS
test "$("$binary" run --raw "$scratch/caught.js")" = expninundefined
early_error 'export function main() { throw
1 }' 'line break after throw'
# An arrow whose body calls a function that returns nothing runs it and gives undefined, async too.
cat > "$scratch/void-arrow.js" <<'SOURCE'
function record(order) { order.lines += 1; }
const add = (order) => record(order);
const later = async (order) => record(order);
const order = { lines: 1 };
const orders = [{ lines: 1 }, { lines: 5 }];
orders.forEach((each) => record(each));
console.log(add(order), order.lines, orders.map((each) => each.lines).join());
later(order).then((value) => console.log(value, order.lines));
SOURCE
test "$("$binary" run "$scratch/void-arrow.js")" = 'undefined 2 2,6
undefined 3'
# In TypeScript, `a >= b` after `a < b` is a comparison, not an instantiation a<b, a> assigned `= b`.
printf '%s\n' 'function compare(a: bigint, b: bigint) { return [a < b, a >= b]; }' 'console.log(compare(1n, 2n).join(), compare(3n, 3n).join());' > "$scratch/compare.ts"
test "$("$binary" run "$scratch/compare.ts")" = 'true,false false,true'
# A syntax error with no reason of its own names what the parser expected there, keywords as written.
printf '%s\n' 'class Order { total( }' > "$scratch/expected.js"
if "$binary" compile --out "$scratch/build/" "$scratch/expected.js" 2> "$scratch/expected.err"; then exit 1; fi
grep -q 'expected.js:1:22: syntax error: expected .*`)` here' "$scratch/expected.err"
# Deep nesting: 400 parenthesized levels and 1000 nested arrows compile and run, 200 called arrows
# compile (past the generated parser's native depth, the VM parses them); deeper nesting is a limit
# at its position, never a syntax error.
ruby -e 'n = 400; puts "export function main() { return #{"(" * n}1#{")" * n}; }"' > "$scratch/deep-parens.js"
test "$("$binary" run "$scratch/deep-parens.js")" = 1
ruby -e 'n = 1000; puts "export function main() { const total = #{"() => " * n}1; return (typeof total).length; }"' > "$scratch/deep-arrows.js"
test "$("$binary" run "$scratch/deep-arrows.js")" = 8
ruby -e 'n = 200; puts "export function main() { return #{"(() => " * n}1#{")()" * n}; }"' > "$scratch/deep-calls.js"
"$binary" compile --out "$scratch/build/" "$scratch/deep-calls.js"
ruby -e 'n = 20000; puts "export function main() { return #{"(" * n}1#{")" * n}; }"' > "$scratch/too-deep.js"
if "$binary" compile --out "$scratch/build/" "$scratch/too-deep.js" 2> "$scratch/too-deep.err"; then exit 1; fi
grep -q 'too-deep.js:1:[0-9]*: nesting deeper than' "$scratch/too-deep.err"
test "$("$binary" run tests/tree-classes.js)" = 0
test "$("$binary" run tests/tree-derived-classes.js)" = 0
test "$("$binary" run tests/tree-class-fields.js)" = 0
test "$("$binary" run tests/tree-module-class.js)" = 0
test "$("$binary" run tests/tree-class-names.js)" = 0
test "$("$binary" run tests/tree-class-private.js)" = 0
test "$("$binary" run tests/tree-class-values.js)" = 0
test "$("$binary" run tests/tree-class-heritage.ts)" = 0
for body in 'class C { #a = 1; m() { return this.#b; } }' 'function f(o) { return o.#a; }' 'class C { #a = 1; m() { return #a; } }'; do
    printf 'export function main(){ %s return 0; }\n' "$body" > "$scratch/invalid-private.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-private.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -Eq 'private name must be declared|private name is read only' "$scratch/error"
done
test "$("$binary" run tests/generators.js)" = 0
test "$("$binary" run tests/global-values.js)" = 0
# A planned global is absent to feature detection and refused, by name, where it is used.
test "$("$binary" run tests/planned-globals.js)" = 0
echo 'export function main() { try { BigUint64Array.of(1); } catch (error) { return 1; } return 2; }' > "$scratch/planned.js"
if "$binary" run "$scratch/planned.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
grep -qx 'tinyscript: unsupported runtime operation: BigUint64Array' "$scratch/error"
# Promise jobs run after main returns, in the order a V8 run of the same program gives.
test "$("$binary" run tests/promises.js)" = 'start
identity true [object Promise]
subclass true true
call true
end
charged a-1 40
declined RangeError: limit exceeded for a-2
finally runs
withResolvers later
try 5
chained 2
allSettled rejected:x,fulfilled:2
any true a,b
race first
self true
all 1,2,3
thenable 20
still rejected: refund failed
0'
# async functions, arrows and methods, await in each position (p2-async).
test "$("$binary" run tests/async.js)" = 'true true AsyncFunction false named 0 true
new TypeError
guard payment declined
guard finally
rejected initializer
rejected TypeError bad card
fallback
caught then getter
closed
ada:1:2
adopted
thenable
closed
declined: limit 300
recurse 10
paid 42
o7-5 2 true yes two 21
0'
# Async functions lowered from the tree: await in a loop, a try, a rejected initializer, methods and arrows.
test "$("$binary" run tests/async-checkout.js)" = 'o1 charged 25
o2 declined: limit 30
TypeError no reason
42 attempt 3: ok
closed o1,closed o2,busy 1,busy 2 true true true true
0'
# The combinators call an array's own or replaced @@iterator (p2-async).
test "$("$binary" run tests/promise-iterables.js)" = 'for-of a-1 a-2
all rejected true
allSettled rejected true
any rejected true
race rejected true
own iterator 40
replaced patched
restored 40,15'
# for await, over a sync and an async iterable (p2-async).
test "$("$binary" run tests/for-await-ticks.js)" = 'pre,constructor,pre,tick 1,tick 2,order o1,caught no constructor,tick 3,tick 4,order o2,tick 5'
test "$("$binary" run tests/for-await.js)" = '10,20,30,order-1,order-2,order-1,closed,caught declined,settled'
test "$("$binary" run tests/async-generators.js)" = 'c1-1a,c1-1b,c1-2a,c1-2b,released c1,c2-1a/c2-1b,released c2,{"value":"stop","done":true},{"done":true},retry timeout,rejected early,[object AsyncGenerator],true,done'
test "$("$binary" run tests/spread-calls.js)" = '12 23 0 bx a @ 7
order o1: 3 lines 3/4/5 pen,ink,pad
3 callee,iterated
5 42 2
5 refund  7 USD refund 9 GBP a+b'
test "$("$binary" run tests/try-returns.ts)" = '5 -1 2'
test "$("$binary" run tests/try-finally-returns.ts)" = 'true false 0 0 7 20'
test "$("$binary" run tests/this-parameter.ts)" = '44 1 total 40 80 5'
for source in 'const f = (this: number) => 1;' 'function f(a: number, this: number) {}'; do
    printf '%s\n' "$source" > "$scratch/this-parameter.ts"
    if "$binary" run "$scratch/this-parameter.ts" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "^tinyscript: this-parameter.ts:1:[0-9]*: syntax error: .*'this' parameter" "$scratch/error"
done
"$binary" compile --out "$scratch/build/" tests/function-text.js
for program in tests/function-text.js "$scratch/build/function-text.wasm"; do
    test "$("$binary" run "$program")" = 'function settle(order) { return order.total; } (order) => -order.total record(entry) { return entry; } open() { return new Ledger(); }
get size() { return 0; } function () { [native code] }'
done
test "$("$binary" run tests/async-arrows.js)" = 'value 5
param 42
caught no
total 6
awaited 6'
test "$("$binary" run --raw tests/async-generator-export/main.js)" = '0 1 2 {"value":"a","done":false} {"value":"x","done":true} {"done":true} [object AsyncGenerator] named default object'
# The entry module's exports are the embedder's: an async generator there has no host form, refused.
printf '%s\n' 'export async function* g() { yield 1; }' > "$scratch/entry-async-generator.js"
if "$binary" run "$scratch/entry-async-generator.js" 2> "$scratch/entry-async-generator.err"; then exit 1; fi
grep -q "an exported async generator has no host form" "$scratch/entry-async-generator.err"
printf '%s\n' 'async function* g() { yield 1; }' 'export { g };' 'export function main() { return 1; }' > "$scratch/entry-async-generator-list.js"
if "$binary" run "$scratch/entry-async-generator-list.js" 2> "$scratch/entry-async-generator.err"; then exit 1; fi
grep -q "an exported async generator has no host form" "$scratch/entry-async-generator.err"
test "$("$binary" run --raw tests/function-constructors.js)" = 'function AsyncFunction 1 true true true false false false false false true true true undefined
function GeneratorFunction 1 true true true false false false false false true true true undefined
function AsyncGeneratorFunction 1 true true true false false false false false true true true undefined'
test "$("$binary" run --script tests/indirect-eval.js)" = "$(cat tests/indirect-eval.expected)"
test "$("$binary" run --script tests/linked-generators.js)" = "$(cat tests/linked-generators.expected)"
test "$("$binary" run --script tests/direct-eval.js)" = "$(cat tests/direct-eval.expected)"
# A module's bindings are out of a direct eval's reach: refused where the eval code reads one, never read wrong.
printf '%s\n' 'let x = 1;' 'export function main() { return (function () { return eval("x"); })(); }' > "$scratch/direct-eval.js"
if "$binary" run "$scratch/direct-eval.js" 2> "$scratch/direct-eval.err"; then exit 1; fi
grep -q "a direct eval reading a binding of" "$scratch/direct-eval.err"
# At a module's top level its bindings are out of a direct eval's reach: refused where it runs.
printf '%s\n' 'export function main() { return eval("1 + 1"); }' 'if (false) eval("2");' > "$scratch/direct-eval.js"
test "$("$binary" run "$scratch/direct-eval.js")" = 2
printf '%s\n' 'export function main() { return 1; }' 'eval("2");' > "$scratch/direct-eval.js"
if "$binary" run "$scratch/direct-eval.js" 2> "$scratch/direct-eval.err"; then exit 1; fi
grep -q "direct eval at a module's top level" "$scratch/direct-eval.err"
test "$("$binary" run --script tests/function-constructor.js)" = "$(cat tests/function-constructor.expected)"
test "$("$binary" run --script tests/linked-async.js)" = "$(cat tests/linked-async.expected)"
test "$("$binary" run --script tests/linked-async-driver.js)" = "$(cat tests/linked-async-driver.expected)"
test "$("$binary" run tests/escaped-names.js)" = 'ReferenceError async is not defined
undefined function Infinity
3 3'
test "$("$binary" run tests/function-tags.js)" = '[object AsyncFunction] [object GeneratorFunction] [object AsyncGeneratorFunction] [object Function] [object AsyncFunction] [object Function]'
test "$("$binary" run tests/async-generator-ticks.js)" = 'tick 1,drained true,closed true,tick 2,refunded refund,settled settled,tick 3'
test "$("$binary" run tests/async-generator-methods.js)" = 'inbox closed
a,b,0,2,4,msg-3,msg-2,{"value":0,"done":false},{"value":9,"done":true},{"done":true}'
test "$("$binary" run tests/async-yield-star.js)" = 'north got note 1,closed north,north done,north-1 north-2 manual-1 manual-2,closed south,south failed: offline,feed done,closed north,{"value":"cancelled","done":true},1+2,TypeError'
# A built-in's refusal carries its reason too.
echo 'export function main() { const Collection = Map; const entries = { [Symbol.iterator]() { return [[1, 2]][Symbol.iterator](); } }; return new Collection(entries).size; }' > "$scratch/collection.js"
if "$binary" run "$scratch/collection.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
grep -qx 'tinyscript: unsupported runtime operation: a collection built from an iterable other than an array, a collection of its kind or a string' "$scratch/error"
# A library call that must convert an object through guest code, in a program that links no wide
# visitor, runs in the library image the CLI's compile cache holds (p1-runtime-compiler; p2-library's
# repro); an executor without one refuses it (tests/embedding.c, library_image).
echo "export function main(){ const u=(n)=>({valueOf(){return 64+n;}}); return String.fromCharCode(u(1))==='A'?0:1; }" > "$scratch/unlinked.js"
test "$("$binary" run "$scratch/unlinked.js")" = '0'
# With the wide visitor linked (a flatMap names it), the same call converts through valueOf.
echo "export function main(){ const u=(n)=>({valueOf(){return 64+n;}}); const k = [1].flatMap((x)=>[x]).length; return String.fromCharCode(u(k))==='A'?0:1; }" > "$scratch/linked.js"
test "$("$binary" run "$scratch/linked.js")" = '0'
# JSON.stringify's library body throws a TypeError, a construction the program itself need not
# make: its image prepares, and the call answers.
echo 'export function main() { return JSON.stringify({total: 4}) === "{\"total\":4}" ? 0 : 1; }' > "$scratch/stringify.js"
test "$("$binary" run "$scratch/stringify.js")" = '0'
# return f() of a call that only throws, and of a call with no value (undefined).
cat > "$scratch/return-never.ts" <<'SOURCE'
function bad() { throw new SyntaxError('Invalid SCXML expression at byte 0'); }
function good() { return 1; }
export function read(id: number) { switch (id) { case 0: return good(); case 1: return bad(); } throw new TypeError('no'); }
export function main() { try { read(1); return 1; } catch (e) { return read(0) === 1 ? 0 : 2; } }
SOURCE
test "$("$binary" run "$scratch/return-never.ts")" = 0
cat > "$scratch/return-void.js" <<'SOURCE'
let hits = 0;
function bump() { hits++; }
function relay(x) { if (x) return bump(); return 2; }
export function main() { return relay(true) === undefined && relay(false) === 2 && hits === 1 ? 0 : 1; }
SOURCE
test "$("$binary" run "$scratch/return-void.js")" = 0
# Array.prototype's generic visitors on values the library image converts: join and toString of
# nested arrays and of numbers, indexOf on an array-like, sort. The library image compiles the wider
# visitor its source names, so each prints its answer, or, while the wider visitor needs what is
# not lowered yet, is refused at run time; neither traps.
for case in 'String([1,[2,[3]]])|1,2,3' 'String([1.5,-0,1e300])|1.5,0,1e+300' 'String([1,2])|1,2' \
    'Array.prototype.indexOf.call(((o) => { o.length = 3; o[0] = "x"; o[2] = "y"; return o; })(new Object()), "y")|2' \
    '((a) => { a.sort(); return a.join(","); })([3,1,2])|1,2,3'; do
    echo "export function main() { console.log(${case%|*}); return 0; }" > "$scratch/generic.js"
    if "$binary" run "$scratch/generic.js" > "$scratch/output" 2> "$scratch/error"; then
        test "$(cat "$scratch/output")" = "${case#*|}
0"
    else
        grep -q 'unsupported runtime operation\|supported profile' "$scratch/error"
    fi
done
# Date (d-date-policy); a subclass constructed with no arguments is refused, naming why.
test "$("$binary" run tests/date.js)" = 0
test "$("$binary" run tests/uint8array.js)" = 0
test "$("$binary" run tests/arraybuffer.js)" = 0
test "$("$binary" run tests/typedarrays.js)" = 0
test "$("$binary" run tests/dataview.js)" = 0
test "$("$binary" run tests/proxy.js)" = 0
# A for-in over a Proxy is refused by name until its traps run in guest code, never a trap of the engine.
echo 'for (const key in new Proxy({ id: 1 }, {})) console.log(key);' > "$scratch/proxy-for-in.js"
if "$binary" run "$scratch/proxy-for-in.js" 2> "$scratch/error"; then exit 1; fi
grep -q "unsupported runtime operation: a for-in or a key listing of a Proxy" "$scratch/error"
test "$("$binary" run tests/json-guest.js)" = 0
test "$("$binary" run tests/finalization-registry.js)" = 0
# Intrinsic families (d-intrinsic-families): a program that names no typed array and no Proxy says so
# in its image, and one that can reach a global by a name made at run time builds every family.
echo 'export function main() { return [1, 2].join(); }' > "$scratch/families-none.js"
"$binary" compile --out "$scratch/families-none.wasm" "$scratch/families-none.js"
grep -q tinyscript.intrinsics "$scratch/families-none.wasm"
"$binary" compile --out "$scratch/families-typed.wasm" tests/typedarrays.js
if grep -q tinyscript.intrinsics "$scratch/families-typed.wasm"; then exit 1; fi
echo 'export function main() { const name = ["Uint8", "Array"].join(""); return new globalThis[name]([7, 8])[1]; }' > "$scratch/families-computed.js"
test "$("$binary" run "$scratch/families-computed.js")" = 8
echo 'var bytes = new this["Float" + "64Array"](2); bytes[1] = 2.5; console.log(bytes[1], typeof this["Pro" + "xy"]);' > "$scratch/families-script.js"
test "$("$binary" run --script "$scratch/families-script.js")" = "2.5 function"
echo 'export function main() { const make = (() => 0).constructor; return make("return new Int8Array([300])[0]")(); }' > "$scratch/families-compiled.js"
test "$("$binary" run "$scratch/families-compiled.js")" = 44
echo 'var cache = new this["Weak" + "Map"](); var key = {}; cache.set(key, new Map([[1, new Set([2])]])); console.log(cache.get(key).get(1).size);' > "$scratch/families-collections.js"
test "$("$binary" run --script "$scratch/families-collections.js")" = 1
echo 'var made = new this["Da" + "te"](86400000); console.log(made.toISOString(), JSON.stringify([made]));' > "$scratch/families-date.js"
test "$("$binary" run --script "$scratch/families-date.js")" = '1970-01-02T00:00:00.000Z ["1970-01-02T00:00:00.000Z"]'
echo 'try { atob("*"); } catch (error) { console.log(error.name, error.code, error instanceof Error); }' > "$scratch/families-web.js"
test "$("$binary" run --script "$scratch/families-web.js")" = "InvalidCharacterError 5 true"
# A replacer function in a program whose own calls are narrower than the replace bodies' calls.
echo 'console.log("ab".replace("a", (c) => c + 1), "ab".replace(/b/, (c) => c + 2), "abab".replaceAll("a", () => "x"));' > "$scratch/replacer.js"
test "$("$binary" run "$scratch/replacer.js")" = "a1b ab2 xbxb"
# Patched Date.now, JSON and Reflect statics are read live, called and as values (d-patched-builtins).
test "$("$binary" run tests/patched-builtins.js)" = 0
# JSON.parse(text) lowers to its intrinsic; a patched member is called, and an argument that runs code keeps the generic call.
"$binary" compile --out "$scratch/build/" tests/patched-builtins.js
"$binary" disassemble "$scratch/build/patched-builtins.wasm" | grep -q 'json_parse'
test "$("$binary" run tests/web.js)" = 0
test "$("$binary" run tests/encoding.js)" = 0
# console with any number of arguments: one message each (WHATWG Console, Logger and Formatter).
test "$("$binary" run --raw tests/console.js)" = '1 a 2 true null undefined
Ann is 42 years, 3.5%%, 7 extra 8
warn [object Object] 1,2
error 1,2,3
 styled
5 %s
NaN NaN
no specifier 1
[object Object]
Symbol(q) %s Symbol(r)
via value
from an array
1 2 3
1
plain
warnerrorlog'
echo 'export function main() { class Day extends Date {} return new Day(5).getTime() === 5 ? new Day().getTime() : 0; }' > "$scratch/date.js"
if "$binary" run "$scratch/date.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
grep -qx 'tinyscript: unsupported runtime operation: a Date subclass constructed with no arguments' "$scratch/error"
# console.log and Date.now read as values finish their call with the direct call's effect; map's call logs
# every argument it passes.
printf '%s\n' 'export function main() { const log = console.log, now = Date.now;' \
    '  log("order 7"); console.log("order 7"); log(7); log(1n); [8].map(log);' \
    '  return typeof now() === "number" && log(0) === undefined ? 0 : 1; }' > "$scratch/effect-natives.js"
test "$("$binary" run "$scratch/effect-natives.js")" = "$(printf 'order 7\norder 7\n7\n1\n8 0 8\n0\n0')"
# JSON.parse and JSON.stringify read as values are functions, by name or by key, in a compiled image too.
echo 'export function main() { const p = JSON.parse, s = JSON["stringify"];
  return p("[2]", (k, v) => k === "0" ? v + 1 : v)[0] + s([1], (k, v) => v).length; }' > "$scratch/json-value.js"
"$binary" compile --out "$scratch/build/" "$scratch/json-value.js"
test "$("$binary" run "$scratch/build/json-value.wasm")" = 6
# Reflect.construct read as a value is refused, by name: its call needs a construct path of its own.
echo 'export function main() { const make = Reflect.construct; return 0; }' > "$scratch/construct-value.js"
if "$binary" compile --out "$scratch/build/" "$scratch/construct-value.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q "Reflect.construct as a value waits for the library image (d-effect-natives)" "$scratch/error"
for invalid in '0.5' 'Infinity' 'Number.NaN' '"+"' '"-0xff"' '"0o8"' '"0x"' '"1_2"' '"123n"'; do
    printf '%s\n' 'function later() { console.log(17); }' \
        "export function main() { return BigInt($invalid, later()); }" > "$scratch/invalid-cast.js"
    if "$binary" run "$scratch/invalid-cast.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
    test "$(cat "$scratch/output")" = 17
    grep -q "uncaught exception" "$scratch/error"
done
test "$("$binary" run tests/decimal.ts)" = 0
"$binary" compile --out "$scratch/build/" tests/division.ts
test "$("$binary" run "$scratch/build/division.wasm")" = 0
for jsop in / %; do
    echo "export function main() { return 1n $jsop 0n; }" > "$scratch/zero.js"
    "$binary" compile --out "$scratch/build/" "$scratch/zero.js"
    if "$binary" run "$scratch/build/zero.wasm" > "$scratch/zero-output" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/zero-output"
done
echo 'export function main() { return Number("1.25e2"); }' > "$scratch/constant-number.js"
"$binary" compile --out "$scratch/build/" "$scratch/constant-number.js"
"$binary" disassemble "$scratch/build/constant-number.wasm" > "$scratch/constant-number.txt"
grep -q 'constructor_original' "$scratch/constant-number.txt"
grep -q 'f64.const bits=0x405f400000000000' "$scratch/constant-number.txt"
test "$("$binary" run "$scratch/build/constant-number.wasm")" = 125
test "$("$binary" run tests/numbers.js)" = 0
test "$("$binary" run tests/declaration-lists.js)" = 0
for js in 'let a=1,a=2;' 'let a=1; var a;' 'let a=1,b=2; var b;' 'const a=1,b;' \
          'for(let a=1,a=2;false;){}'; do
    echo "export function main(){ $js return 0; }" > "$scratch/invalid-list.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-list.js" > "$scratch/error" 2>&1; then exit 1; fi
done
test "$("$binary" run tests/uri.js)" = 0
test "$("$binary" run tests/math-realm.js)" = 0
test "$("$binary" run tests/math-functions.js)" = 0
test "$("$binary" run tests/math-coercion.js)" = 0
test "$("$binary" run tests/number-members.js)" = 0
test "$("$binary" run tests/math-annotated.ts)" = 0
test "$("$binary" run tests/numeric-globals.js)" = 0
test "$("$binary" run tests/numeric-formatting.js)" = 0
test "$("$binary" run tests/numeric-radix.js)" = 0
test "$("$binary" run tests/numeric-boxes.js)" = 0
test "$("$binary" run tests/booleans.js)" = 0
test "$("$binary" run tests/symbol-boxes.js)" = 0
test "$("$binary" run tests/guest-coercion.js)" = 0
test "$("$binary" run tests/construct.js)" = 0
test "$("$binary" run tests/new-target.js)" = 0
test "$("$binary" run tests/classes.js)" = 0
test "$("$binary" run tests/derived-classes.js)" = 0
test "$("$binary" run tests/super-properties.js)" = 0
test "$("$binary" run tests/accessor-declarations.js)" = 0
test "$("$binary" run tests/class-fields.js)" = 0
test "$("$binary" run tests/class-fields.ts)" = 22
test "$("$binary" run tests/modifier-fields.ts)" = '"1,2,3,4,5,6,7,8,9"'
for member in 'constructor = 1;' 'static prototype = 1;' 'static { return; }' 'x = arguments;' 'x = () => typeof arguments;'; do
    printf 'export function main(){ class C { %s } return C; }\n' "$member" > "$scratch/invalid-field.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-field.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -Eq 'reserved class field|return outside a function|arguments is forbidden|arguments in a class field' "$scratch/error"
done
for member in 'get v(x){}' 'set v(){}' 'set v(x,y){}' 'get constructor(){}' 'static set prototype(v){}'; do
    printf 'export function main(){ class C { %s } return C; }\n' "$member" > "$scratch/invalid-accessor.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-accessor.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -Eq 'getter|setter|reserved class accessor' "$scratch/error"
done
test "$("$binary" run tests/reflect-construct.js)" = 0
test "$("$binary" run tests/reflect-properties.js)" = 0
test "$("$binary" run tests/reflect-set.js)" = 0
test "$("$binary" run tests/delete.js)" = 0
for name in 'field' '((field))' 'undefined'; do
    echo "export function main(){ return delete $name; }" > "$scratch/invalid-delete.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-delete.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q 'unqualified' "$scratch/error"
done
for statement in 'const invalid = new.target;' 'const invalid = () => new.target;'; do
    echo "$statement export function main() { return invalid; }" > "$scratch/invalid-new-target.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-new-target.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -Eq 'new.target requires an enclosing function|new.target outside a function' "$scratch/error"
done
test "$("$binary" run tests/control.js)" = 0
test "$("$binary" run tests/regexp-search.js)" = 0
test "$("$binary" run tests/regexp-exec.js)" = 0
test "$("$binary" run tests/regexp-string.js)" = 0
test "$("$binary" run tests/regexp-guest.js)" = 0
test "$("$binary" run tests/regexp-resume.js)" = 0
test "$("$binary" run tests/regexp-property.js)" = 0
test "$("$binary" run tests/unicode-identifiers.js)" = 35
test "$("$binary" run tests/debugger.js)" = 0
# U+2028 and U+2029 separate a keyword from the next statement.
printf 'export function main(){ debugger\342\200\250debugger\342\200\251return 5; }\n' > "$scratch/asi-debugger.js"
test "$("$binary" run "$scratch/asi-debugger.js")" = 5
printf '%s\n' 'export function main(){ debugger return 1; }' > "$scratch/invalid-debugger.js"
if "$binary" compile --out "$scratch/build/" "$scratch/invalid-debugger.js" > "$scratch/error" 2>&1; then exit 1; fi
test "$("$binary" run tests/heap.ts)" = 45
test "$("$binary" run tests/sets.js)" = 0
test "$("$binary" run tests/map-set-members.js)" = 0
"$binary" compile --out "$scratch/build/" tests/maps.ts
test "$("$binary" run "$scratch/build/maps.wasm")" = 0
test "$("$binary" run tests/type-names.ts)" = 0
"$binary" compile --out "$scratch/build/" tests/arrays.ts
test "$("$binary" run "$scratch/build/arrays.wasm")" = 0
"$binary" compile --out "$scratch/build/" tests/array-methods.ts
test "$("$binary" run "$scratch/build/array-methods.wasm")" = 0
test "$("$binary" run tests/array-constructor.js)" = 0
test "$("$binary" run tests/type-arguments.ts)" = 0
printf '%s\n' 'export function main(){const ctor=Array<number>;return ctor(1,2).length;}' > "$scratch/erased.ts"
"$binary" compile --out "$scratch/build/" "$scratch/erased.ts"
printf '%s\n' 'export function main(){const ctor=Array;return ctor(1,2).length;}' > "$scratch/plain.ts"
"$binary" compile --out "$scratch/build/" "$scratch/plain.ts"
same_functions "$scratch/build/erased.wasm" "$scratch/build/plain.wasm"
test "$("$binary" run "$scratch/build/erased.wasm")" = "$("$binary" run "$scratch/build/plain.wasm")"
test "$("$binary" run tests/array-iterator-dispatch.js)" = 0
test "$("$binary" run tests/set-prefix.js)" = 0
test "$("$binary" run tests/record-layouts.js)" = 0
test "$("$binary" run tests/array-copy.js)" = 0
test "$("$binary" run tests/array-join.js)" = 0
test "$("$binary" run tests/register-block-array-writes.js)" = 0
test "$("$binary" run tests/array-reorder.js)" = 0
test "$("$binary" run tests/array-splice.js)" = 0
test "$("$binary" run tests/array-sort.js)" = 0
test "$("$binary" run tests/array-from.js)" = 0
test "$("$binary" run tests/array-flat-map.js)" = 0
test "$("$binary" run tests/array-to-locale-string.js)" = 0
test "$("$binary" run tests/array-unscopables.js)" = 0
test "$("$binary" run tests/object-group-by.js)" = 0
test "$("$binary" run tests/object-from-entries.js)" = 0
test "$("$binary" run tests/array-concat.js)" = 0
test "$("$binary" run tests/concat-sparse.js)" = "33:0=0,4=a,18=b,31=c,32=9 12:5=p,7=c 6:2=own,4=up 2000000003:w,y,false 3000000000:r,s,false
0"
test "$("$binary" run --script tests/bigint-objects.js)" = 'SyntaxError SyntaxError SyntaxError SyntaxError 1 0 1670139203496 SyntaxError SyntaxError SyntaxError 12 1 TypeError TypeError TypeError TypeError'
# { a = 1 } in an object literal is a SyntaxError; as a destructuring pattern it is a default.
printf 'export function main() { const o = { a = 1 }; return 0; }\n' > "$scratch/cover-name.js"
if "$binary" run "$scratch/cover-name.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: an initializer in an object literal' "$scratch/error"
printf 'let a, b;\n({a = 1} = {});\n[{b = 2}] = [{}];\nconst f = ({c = 3}) => c;\nconst {d = 5} = {};\nconsole.log(a, b, f({}), d);\n' > "$scratch/cover-pattern.js"
test "$("$binary" run --script "$scratch/cover-pattern.js")" = '1 2 3 5'
# A string key __proto__ sets the prototype by its value, its escapes decoded; a near miss or a computed key is a field.
cat > "$scratch/proto-escape.js" <<'JS'
const p = {k: 1};
const a = {'\x5f_proto__': p}, b = {"__proto\u{5f}_": p}, c = {"__proto__x": p}, d = {'\x5f_proto_': p}, e = {["__proto__"]: p};
console.log([a, b, c, d, e].map(o => Object.getPrototypeOf(o) === p).join(), Object.keys(e).join());
JS
test "$("$binary" run --script "$scratch/proto-escape.js")" = 'true,true,false,false,false __proto__'
test "$("$binary" run tests/json-raw.js)" = 0
test "$("$binary" run tests/json-reviver.js)" = 0
test "$("$binary" run tests/json-replacer.js)" = 0
test "$("$binary" run tests/logical-assignment.js)" = 0
test "$("$binary" run tests/destructuring-declarations.js)" = 0
test "$("$binary" run tests/destructuring-heads.js)" = 0
test "$("$binary" run tests/destructuring-parameters.js)" = 0
test "$("$binary" run tests/arguments-object.js)" = 0
test "$("$binary" run tests/assignment-patterns.js)" = 0
test "$("$binary" run tests/pattern-object-defaults.js)" = 0
test "$("$binary" run tests/parameter-pattern-closures.js)" = 0
test "$("$binary" run tests/undeclared-writes.js)" = 0
early_error 'export function main() { const f = function ([...x, y]) { return x; }; return f([]); }' 'Rest element must be last element'
early_error 'export function main() { let a, b; [...a, b] = []; return 0; }' 'Rest element must be last element'
early_error 'export function main() { let a, b; ({...a, b} = {}); return 0; }' 'Rest element must be last element'
early_error 'export function main() { let a; ({...a,} = {}); return 0; }' 'Rest element must be last element'
early_error 'export function main() { let a; [...a = 1] = []; return 0; }' 'Invalid destructuring assignment target'
early_error 'export function main() { let a, b; [[(a, b)]] = [[]]; return 0; }' 'Invalid destructuring assignment target'
early_error 'export function main() { const o = {}; [o?.total] = [1]; return 0; }' 'Invalid destructuring assignment target'
early_error 'export function main() { const { static: rate, yield } = {}; return rate; }' '.'
early_error 'export function main() { ({ let } = {}); return 0; }' '.'
test "$("$binary" run --script tests/script-pattern-const.js)" = ok
test "$("$binary" run tests/pattern-generator-return.js)" = 0
# TypeScript enums: the output tsc's emit gives under Node (tests/enums.expected).
"$binary" run tests/enums.ts > "$scratch/enums.out"
cmp "$scratch/enums.out" tests/enums.expected
test "$("$binary" run tests/enum-module/main.ts)" = 'Paid 9 8 3'
test "$("$binary" run tests/enum-shared/main.ts)" = 'true true Idle'
test "$("$binary" run tests/enum-shared/main2.ts)" = 'true 5 5'
printf '%s\n' 'enum Tier { Gold = 1, Silver }' 'console.log(Tier.Silver, Tier[1], (globalThis as any).Tier === Tier);' > "$scratch/script-enum.ts"
test "$("$binary" run --script "$scratch/script-enum.ts")" = '2 Gold true'
printf '%s\n' 'const enum Priority { Low = 1 }' 'console.log(Priority);' > "$scratch/const-enum.ts"
if "$binary" run "$scratch/const-enum.ts" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: a const enum can only be read through its members' "$scratch/error"
printf '%s\n' 'const enum Priority { Low = 1 }' 'console.log(Priority.High);' > "$scratch/const-enum.ts"
if "$binary" run "$scratch/const-enum.ts" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: a const enum has no member of that name' "$scratch/error"
"$binary" run tests/enum-initializers.ts > "$scratch/enums.out"
cmp "$scratch/enums.out" tests/enum-initializers.expected
"$binary" run tests/enum-types.ts > "$scratch/enums.out"
cmp "$scratch/enums.out" tests/enum-types.expected
"$binary" run tests/enum-folding.ts > "$scratch/enums.out"
cmp "$scratch/enums.out" tests/enum-folding.expected
# A const enum's member read compiles to its constant.
printf '%s\n' 'const enum Priority { Low = 1, High = Low | 2 }' 'export function high() { return Priority.High; }' > "$scratch/const-enum.ts"
"$binary" compile -g --out "$scratch/build/" "$scratch/const-enum.ts"
"$binary" disassemble "$scratch/build/const-enum.wasm" | awk '/^func [0-9]+ high$/{p=1;next} /^func/{p=0} p' > "$scratch/high.code"
grep -q 'f64.const bits=0x4008000000000000' "$scratch/high.code"
test "$(grep -c 'call\|global.get' "$scratch/high.code")" = 0
printf '%s\n' 'enum Fee { Late = Later, Later = 4 }' 'console.log(Fee.Late);' > "$scratch/enum-forward.ts"
if "$binary" run "$scratch/enum-forward.ts" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: an enum member initializer cannot name a member declared after it' "$scratch/error"
# A const enum's member at the head of a longer chain; a template member name; tsc's name errors.
printf '%s\n' 'const enum Fee { Rate = 1.5, Label = "label" }' 'enum Tier { [`gold`] = 2 }' 'console.log(Fee.Rate.toFixed(2), Fee.Label.length, Tier.gold, Tier[2]);' > "$scratch/enum-chain.ts"
test "$("$binary" run "$scratch/enum-chain.ts")" = '1.50 5 2 gold'
printf '%s\n' 'const enum Fee { 1 = 4 }' > "$scratch/enum-name.ts"
if "$binary" run "$scratch/enum-name.ts" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: an enum member cannot have a numeric name' "$scratch/error"
printf '%s\n' 'const key = "x";' 'enum Fee { [key] = 4 }' > "$scratch/enum-name.ts"
if "$binary" run "$scratch/enum-name.ts" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: computed property names are not allowed in enums' "$scratch/error"
early_error 'export function main() { let total; ({ total = yield } = {}); return total; }' 'yield is a reserved word outside a generator'
early_error 'export function* lines() { const each = () => yield; return each; }' 'yield is a reserved word outside a generator'
early_error 'export function main() { for (const [sku] = [1] of []) {} return 0; }' 'a for-in or for-of head may not have an initializer'
early_error 'export function main() { [{ get total() { return 1; } }] = [{}]; return 0; }' 'Invalid destructuring assignment target'
early_error 'export function main() { let rest; ({...{ rest }} = {}); return 0; }' 'Invalid destructuring assignment target'
# In a class static block, an arrow's body may bind await (ConciseBody is ~Await); its parameters may not.
printf '%s\n' 'class Ledger { static { (() => { var [await] = [1]; }); } }' 'console.log("ok");' > "$scratch/static-await.js"
test "$("$binary" run --script "$scratch/static-await.js")" = ok
printf '%s\n' 'class Ledger { static { ((await) => 0); } }' > "$scratch/static-await-parameter.js"
if "$binary" run --script "$scratch/static-await-parameter.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: ' "$scratch/error"
test "$("$binary" run tests/spread.js)" = 0
test "$("$binary" run tests/for-heads.js)" = 0
test "$("$binary" run tests/using.js)" = 0
test "$("$binary" run --raw tests/using-for-of.js)" = "b1d1b-b2d2|dyd3dyd4|d0d1t11|trued5d6|56"
test "$("$binary" run tests/await-using.js)" = "bs3s2a1|trueaebody|ta5tts6|true"
test "$("$binary" run --raw tests/using-module.js)" = topdca
# A comment between a chain's tails (pi-schema's idn-hostname.js: .replace(...) // c, then .normalize()).
printf 'export function main() {\n    return "ab"\n        .replace("a", "x") // first\n        .replace("b", "y") /* second */ .toUpperCase();\n}\n' > "$scratch/chain-comment.js"
test "$("$binary" run --raw "$scratch/chain-comment.js")" = XY
printf 'using c = null;\n' > "$scratch/script-using.js"
if "$binary" run --script "$scratch/script-using.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q "syntax error: a using declaration at a script's top level" "$scratch/error"
# A case clause's let read from a later clause the switch entered directly is in its dead zone.
cat > "$scratch/case-zone.js" <<'JS'
function read(k) { switch (k) { case 0: let c = "set"; case 1: return c; } }
export function main() {
    let r = read(0);
    try { read(1); r += " no"; } catch (e) { r += " " + e.name; }
    return r;
}
JS
test "$("$binary" run --raw "$scratch/case-zone.js")" = "set ReferenceError"
# A let, const or using read before its declaration, or in its own initializer, is in its dead zone.
cat > "$scratch/early-reads.js" <<'JS'
export function main() {
    let r = "";
    try { { x; using x = null; } } catch (e) { r += e.name[0]; }
    try { y; let y = 1; } catch (e) { r += e.name[0]; }
    try { const z = z; } catch (e) { r += e.name[0]; }
    return r + typeof (undeclared);
}
JS
test "$("$binary" run --raw "$scratch/early-reads.js")" = "RRRundefined"
test "$("$binary" run tests/iterator-close.js)" = 0
test "$("$binary" run tests/block-shadowing.ts)" = 0
"$binary" compile --out "$scratch/build/" tests/block-shadowing.ts
if "$binary" disassemble "$scratch/build/block-shadowing.wasm" | grep -q cell_new; then exit 1; fi
# Compiled before native IDs were pinned. Deliberately retain this exact image.
test "$("$binary" run tests/images/native-ids.wasm)" = 0
test "$("$binary" run tests/function-properties.js)" = 0
test "$("$binary" run tests/function-invocation.js)" = 0
test "$("$binary" run tests/array-visitor-identities.js)" = 0
test "$("$binary" run tests/array-species.js)" = 0
# A function after a comment, with another between async and function (the parser attaches the
# second before the function among its parent's children).
printf 'let f = /* b */async /* a */ function F() { };\nconsole.log(String(f));\n' > "$scratch/async-comments.js"
test "$("$binary" run "$scratch/async-comments.js")" = 'async /* a */ function F() { }'
# Source text in every image (d-tostring-sources), from source and from an image compiled with -g.
test "$("$binary" run tests/function-source.js)" = 0
"$binary" compile -g --out "$scratch/build/" tests/function-source.js
test "$("$binary" run "$scratch/build/function-source.wasm")" = 0
# A function compiled at run time reads, calls, constructs, compares and prints as the same function
# compiled ahead of time; its source text is kept beside a debug image, as the program's is.
test "$("$binary" run tests/linked-parity.js)" = 0
"$binary" compile -g --out "$scratch/build/" tests/linked-parity.js
test "$("$binary" run "$scratch/build/linked-parity.wasm")" = 0
# What it throws is at the same line and column, in the file "anonymous".
if "$binary" run tests/linked-parity-aot.js 2> "$scratch/aot.err"; then exit 1; fi
if "$binary" run tests/linked-parity-throw.js 2> "$scratch/linked.err"; then exit 1; fi
grep -q "at linked-parity-aot.js:3:13$" "$scratch/aot.err"
grep -q "at anonymous:3:13$" "$scratch/linked.err"
cat > "$scratch/source-spelling.ts" <<'EOF'
function typed<T>(x: T): T { return x; }
export function main() { return typed.toString() === "function typed<T>(x: T): T { return x; }" ? 0 : 1; }
EOF
"$binary" compile -g --out "$scratch/build/" "$scratch/source-spelling.ts"
test "$("$binary" run "$scratch/build/source-spelling.wasm")" = 0
test "$("$binary" run tests/function-bind.js)" = 0
test "$("$binary" run tests/instanceof.js)" = 0
test "$("$binary" run tests/mixed-prototypes.js)" = 0
test "$("$binary" run tests/extensibility.js)" = 0
test "$("$binary" run tests/integrity.js)" = 0
"$binary" compile --out "$scratch/build/" tests/array-mutator-dispatch.js
test "$("$binary" run "$scratch/build/array-mutator-dispatch.wasm")" = 0
"$binary" compile --out "$scratch/build/" tests/array-search.js
test "$("$binary" run "$scratch/build/array-search.wasm")" = 0
test "$("$binary" run tests/for-of.ts)" = 0
test "$("$binary" run tests/to-string.ts)" = 0
"$binary" compile --out "$scratch/build/" tests/symbols.ts
test "$("$binary" run "$scratch/build/symbols.wasm")" = 0
test "$("$binary" run tests/module-cycle)" = 0
"$binary" compile --out "$scratch/build/" tests/module-effects
test "$("$binary" run "$scratch/build/index.wasm")" = "$(printf 'queue ready\nreconnect\n2')"
printf 'const a = 1;\n' > "$scratch/quiet.js"
test -z "$("$binary" run "$scratch/quiet.js")"
printf 'throw new RangeError("startup");\nexport function main(){ console.log(17); }' > "$scratch/rejected.js"
if "$binary" run "$scratch/rejected.js" > "$scratch/out" 2> "$scratch/error"; then exit 1; fi
test ! -s "$scratch/out"
grep -q "uncaught exception" "$scratch/error"
# Top-level await (p2-async): the start runs the jobs, then a fulfilled body goes on, a rejected one
# throws its reason, and one still waiting throws (d-tla-settle).
"$binary" compile --out "$scratch/build/" tests/top-level-await
for program in tests/top-level-await "$scratch/build/index.wasm"; do
    test "$("$binary" run "$program")" = "$(printf 'rates loaded\norders 420 840\n2')"
done
if "$binary" run tests/top-level-await/declined.js 2> "$scratch/error"; then exit 1; fi
test "$(head -n 1 "$scratch/error")" = 'tinyscript: uncaught exception: RangeError: payment declined'
if "$binary" run tests/top-level-await/stalled.js 2> "$scratch/error"; then exit 1; fi
test "$(head -n 1 "$scratch/error")" = 'tinyscript: uncaught exception: Error: top-level await did not settle'
test "$("$binary" run tests/top-level-await-order)" = "$(printf 'rates loaded\nrates job\nprices start\nprices job\norder 420 at 2\nindex job\n0')"
test "$("$binary" run tests/await-names.js)" = 17
"$binary" compile --out "$scratch/build/" tests/await-names.js
if "$binary" disassemble "$scratch/build/await-names.wasm" | grep -q promise_operation; then exit 1; fi
"$binary" compile --out "$scratch/build/" tests/module-bindings/index.js
test "$("$binary" run "$scratch/build/index.wasm")" = 0
test "$("$binary" run tests/collection-dispatch.js)" = 0
# Collections from any iterable: the iterator protocol, closed when an add throws (tests/collection-iterables.expected is Node's output).
"$binary" run tests/collection-iterables.js > "$scratch/collection-iterables.out"
cmp "$scratch/collection-iterables.out" tests/collection-iterables.expected
# A function's new Set(x) sites share the iterator protocol's frame slots: 120 bindings of them fit its 256 locals.
{ echo 'function* g(n) { for (let i = 0; i < n; i++) yield i; }'; echo 'function many() {'; i=1; while [ $i -le 120 ]; do echo "  const s$i = new Set(g($((i % 3 + 1))));"; i=$((i + 1)); done
  echo '  return s1.size + s120.size; }'; echo 'console.log(many(), new Map(new Map((function* () { yield [1, new Set(g(2))]; })()).entries()).get(1).size);'; } > "$scratch/collection-sites.js"
test "$("$binary" run "$scratch/collection-sites.js")" = '3 2'
# Spreads of iterables share the iterator protocol's frame slots too: 120 of them in one function.
{ echo 'function many(t, s) {'; i=1; while [ $i -le 120 ]; do echo "  const a$i = [...t, ...s];"; i=$((i + 1)); done
  echo '  return a1.length + a120.length; }'; echo 'console.log(many("ab", new Set([1, 2])), [...[...new Set("abca")].map((c) => [...c + c]).flat()].join(""));'; } > "$scratch/spread-sites.js"
test "$("$binary" run "$scratch/spread-sites.js")" = '8 aabbcc'
# performance.now() and timeOrigin, as Node gives them (tests/performance.expected).
"$binary" run tests/performance.js > "$scratch/performance.out"
cmp "$scratch/performance.out" tests/performance.expected
# Properties of strings and \q{...} strings under v, as Node gives them (tests/regexp-strings.expected).
"$binary" run tests/regexp-strings.js > "$scratch/regexp-strings.out"
cmp "$scratch/regexp-strings.out" tests/regexp-strings.expected
# A backtrack stack grows from the executor's allocator: a quantified alternation over 20,000 iterations.
echo 'console.log(/^(?:ab|a)+$/.test("ab".repeat(20000)), "x".repeat(20000).replace(/(x|y)+/, "z"), /^\p{RGI_Emoji}+$/v.test("👍🏽".repeat(3000)));' > "$scratch/backtrack.js"
test "$("$binary" run "$scratch/backtrack.js")" = 'true z true'
# An object spread or rest of a Proxy is refused, not trapped: its ownKeys and getOwnPropertyDescriptor traps are guest calls.
echo 'const p = new Proxy({a: 1}, {}); const {a, ...rest} = p; console.log(a, rest);' > "$scratch/proxy-rest.js"
if "$binary" run "$scratch/proxy-rest.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
grep -qx 'tinyscript: unsupported runtime operation: an object spread or rest of a Proxy (its ownKeys and getOwnPropertyDescriptor traps are guest calls)' "$scratch/error"
test "$("$binary" run tests/string-filling.js)" = 0
test "$("$binary" run tests/string-patterns.js)" = 0
test "$("$binary" run tests/string-case.js)" = 0
test "$("$binary" run tests/string-normalize.js)" = 0
test "$("$binary" run tests/tagged-template.js)" = 0
test "$("$binary" run tests/module-types)" = "orders A-7
0"
test "$("$binary" run tests/module-forms)" = 0
test "$("$binary" run tests/module-namespace)" = 0
if "$binary" run tests/module-namespace-refusal 2> "$scratch/refusal"; then exit 1; fi
grep -q 'unsupported runtime operation: a module namespace object as a prototype' "$scratch/refusal"
test "$("$binary" run tests/enumerability.js)" = 0
test "$("$binary" run tests/own-properties.js)" = 0
test "$("$binary" run tests/descriptors.js)" = 0
# declare and abstract fields define nothing; an abstract class runs as a class; an index
# signature is erased (TypeScript's class members that have no run-time effect).
cat > "$scratch/ambient-fields.ts" <<'SOURCE'
abstract class Order {
  declare total: number;
  declare static region: string;
  abstract status: string;
  [key: string]: unknown;
  lines = 1;
  count() { return this.lines + 1; }
}
class Refund extends Order { status = "open"; }
class Base { amount = 5; }
class Payment extends Base { declare amount: number; }
const refund = new Refund();
console.log(Object.keys(refund).join(), "total" in refund, "region" in Order, refund.count(), new Payment().amount);
SOURCE
test "$("$binary" run "$scratch/ambient-fields.ts")" = 'lines,status false false 2 5'
# Overload signatures and abstract methods define nothing; the implementation is the method.
cat > "$scratch/method-signatures.ts" <<'SOURCE'
abstract class Shape {
  abstract area(): number;
  describe(): string { return "area " + this.area(); }
}
class Square extends Shape {
  side: number;
  constructor(side: string);
  constructor(side: number);
  constructor(side: any) { super(); this.side = Number(side); }
  area() { return this.side * this.side; }
  scale(by: number): Square;
  scale(by: any) { return new Square(this.side * Number(by)); }
}
const square = new Square("3");
console.log(square.describe(), square.scale(2).area(), Object.getOwnPropertyNames(Square.prototype).join());
SOURCE
test "$("$binary" run "$scratch/method-signatures.ts")" = 'area 9 36 constructor,area,scale'
# TypeScript parameter properties (p2-parameter-properties): each program prints what tsc's ES2022 emit
# (useDefineForClassFields) prints under Node; the expected text was recorded from Node.
cat > "$scratch/expected-parameter-property-order" <<'OUTPUT'
before super 7 0
base field early undefined
base field late undefined
base default
base body 3 total|label|early|late
refund field undefined
refund field2 undefined
after super late 6 total|label|early|late|reason|amount|first|second
total,label,early,late,reason,amount,first,second
OUTPUT
"$binary" run tests/parameter-property-order.ts > "$scratch/actual-parameter-property-order"
cmp "$scratch/expected-parameter-property-order" "$scratch/actual-parameter-property-order"
cat > "$scratch/expected-parameter-properties" <<'OUTPUT'
body o1 10 eu undefined 99
id,total,region,tags {"id":"o1","total":10,"region":"eu"}
1 3
b false
5 price
anon x
{"base":4,"doubled":null}
1 2 4 7
{"a":1,"b":2}
OUTPUT
"$binary" run tests/parameter-properties.ts > "$scratch/actual-parameter-properties"
cmp "$scratch/expected-parameter-properties" "$scratch/actual-parameter-properties"
# The forms tsc refuses are early errors with its reasons; super() off the body's statements is refused.
for form in 'constructor(public { total }: { total: number }) {}|using a binding pattern' \
            'constructor(public ...totals: number[]) {}|using a rest parameter' \
            'refund(private total: number) {}|only allowed in a constructor implementation'; do
    echo "class Order { ${form%%|*} }" > "$scratch/parameter-property-error.ts"
    if "$binary" run "$scratch/parameter-property-error.ts" 2> "$scratch/parameter-property-error.err"; then exit 1; fi
    grep -q "syntax error: A parameter property .*${form##*|}" "$scratch/parameter-property-error.err"
done
echo 'class Payment {} class Refund extends Payment { constructor(readonly full: boolean) { if (full) super(); else super(); } } new Refund(true);' > "$scratch/parameter-property-super.ts"
if "$binary" run "$scratch/parameter-property-super.ts" 2> "$scratch/parameter-property-super.err"; then exit 1; fi
grep -q "super() must be a statement of the constructor's body" "$scratch/parameter-property-super.err"
# A parameter named readonly is a name.
echo 'function total(readonly: number) { return readonly + 1; } console.log(total(2));' > "$scratch/readonly-name.ts"
test "$("$binary" run "$scratch/readonly-name.ts")" = 3
# An anonymous function or class exported by default is named "default", inside parentheses too;
# a comma sequence names nothing.
mkdir -p "$scratch/default-name"
echo 'import order from "./order.js"; import refund from "./refund.js"; import total from "./total.js"; console.log(order.name, refund.name, JSON.stringify(total.name));' > "$scratch/default-name/main.js"
echo 'export default (function () { return 1; });' > "$scratch/default-name/order.js"
echo 'export default ( /* refund */ class {} );' > "$scratch/default-name/refund.js"
echo 'export default (0, function () {});' > "$scratch/default-name/total.js"
test "$("$binary" run "$scratch/default-name/main.js")" = 'default default ""'
test "$("$binary" run tests/define-property.js)" = 0
# await using at a module's top runs (tests/using-module.js); `using` is still a name.
echo 'await using session = null; export function main() { return session === null; }' > "$scratch/await-using.js"
test "$("$binary" run "$scratch/await-using.js")" = true
echo 'let using = 4; console.log(using);' > "$scratch/using-name.js"
test "$("$binary" run "$scratch/using-name.js")" = 4
test "$("$binary" run tests/object-assign.js)" = "writing first
0"
test "$("$binary" run tests/define-properties.js)" = "reading bag
0"
test "$("$binary" run tests/accessor-enumeration.js)" = "read first
read first
read first
0"
test "$("$binary" run tests/descriptor-input.js)" = "reading descriptor
0"
test "$("$binary" run tests/accessors.js)" = "getter entered
setter entered
0"
test "$("$binary" run tests/string-prototype.js)" = 0
test "$("$binary" run tests/string-builders.js)" = 0
test "$("$binary" run tests/string-boxes.js)" = 0
test "$("$binary" run tests/intrinsic-constructors.js)" = 0
test "$("$binary" run tests/error-constructors.js)" = 0
test "$("$binary" run tests/aggregate-error.js)" = 0
test "$("$binary" run tests/iterator-protocol.js)" = 0
test "$("$binary" run tests/object-prototype-exotics.js)" = 0
test "$("$binary" run tests/same-value.js)" = 0
# Every import arity infers its own WASM signature. Larger literals still work
# through incremental property definitions.
for count in 1 2 6 7 19 20 31 32 33; do
    awk -v n="$count" 'BEGIN {
        printf "export function main(){const row={"
        for (i=1;i<=n;++i) printf "%sf%d:%d", i==1 ? "" : ",", i, i
        print "};return Number(row.f" n ");}"
    }' > "$scratch/fields.js"
    "$binary" compile --out "$scratch/build/fields.wasm" "$scratch/fields.js"
    test "$("$binary" run "$scratch/build/fields.wasm")" = "$count"
    "$binary" disassemble "$scratch/build/fields.wasm" > "$scratch/fields-assembly"
    if test "$count" -le 32; then
        grep -Eq '^func [0-9]+ shape_literal$' "$scratch/fields-assembly"
    elif grep -Eq '^func [0-9]+ shape_literal$' "$scratch/fields-assembly"; then exit 1; fi
done
for src in property-keys ordinary-objects object-literals object-methods own-keys callbacks closures array-visitors reflect-apply weak-collections weak-refs regex bigint-width loose-equality json update-expressions templates math-order string-methods exceptions finally errors language-errors reference-errors concat string-dispatch concise-methods object-spread; do
    "$binary" compile --out "$scratch/build/" "tests/$src.ts"
    test "$("$binary" run "$scratch/build/$src.wasm")" = 0
done
cp tests/templates.ts "$scratch/templates.js"
test "$("$binary" run "$scratch/templates.js")" = 0
cat > "$scratch/template-symbol.js" <<'JS'
function later() { console.log(17); return 1; }
export function main() { return `${Symbol()}${later()}`; }
JS
if "$binary" run "$scratch/template-symbol.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
test ! -s "$scratch/output"
grep -q "TypeError: Cannot convert a Symbol to a string" "$scratch/error"
test "$("$binary" run tests/var.js)" = 0
test "$("$binary" run tests/bits.js)" = 0
test "$("$binary" run tests/mutable-locals.js)" = 0
test "$("$binary" run tests/member-compound.js)" = 0
for expr in '1n | later()' 'Symbol() & later()' '2n >>> BigInt(later())' '~Symbol(later())'; do
    printf 'function later(){console.log(17);return 1;} export function main(){return %s;}\n' "$expr" > "$scratch/bit-error.js"
    if "$binary" run "$scratch/bit-error.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
    test "$(cat "$scratch/output")" = 17
    grep -q "uncaught exception" "$scratch/error"
done
cp tests/var.js "$scratch/vars.ts"
test "$("$binary" run "$scratch/vars.ts")" = 0
for declarations in 'let x=1; var x;' 'var x; let x=2;' 'let x; if(false){var x;}' '{var x; let x;}' 'const x;'; do
    printf 'export function main(){ %s return 0; }\n' "$declarations" > "$scratch/invalid-bindings.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-bindings.js" > "$scratch/error" 2>&1; then exit 1; fi
done
for expr in 'Math.max(1n, later())' 'Math.floor(Symbol(), later())' 'Math.min(0, Symbol(), later())'; do
    printf 'function later(){console.log(17);return 1;} export function main(){return %s;}\n' "$expr" > "$scratch/math-error.js"
    if "$binary" run "$scratch/math-error.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
    test "$(cat "$scratch/output")" = 17
    grep -q "uncaught exception" "$scratch/error"
done
for body in 'const o = {}; o.self = o; return JSON.stringify(o);' 'return JSON.stringify([1n]);'; do
    printf 'export function main(){ %s }\n' "$body" > "$scratch/json-cycle.js"
    "$binary" compile --out "$scratch/build/" "$scratch/json-cycle.js"
    if "$binary" run "$scratch/build/json-cycle.wasm" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/error"
done
for invalid_json in '01' '+1' '1.' '1e+' 'TRUE' 'null false' '[1,]' '{"x":1,}' '{"x" 2}' '[}' '"\\x41"' '"\\u123"' '/*comment*/ 0'; do
    printf "export function main(){ return JSON.parse('%s'); }\n" "$invalid_json" > "$scratch/json-error.js"
    "$binary" compile --out "$scratch/build/" "$scratch/json-error.js"
    if "$binary" run "$scratch/build/json-error.wasm" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/error"
done
for operation in 'new WeakMap().set(1,2)' 'new WeakSet().add(Symbol.for("registered"))' 'new WeakMap([[null, 1]])' 'new WeakSet([undefined])' 'new WeakRef()' 'new WeakRef(Symbol.for("registered"))'; do
    echo "export function main(){ $operation; return 0; }" > "$scratch/invalid-weak.js"
    "$binary" compile --out "$scratch/build/" "$scratch/invalid-weak.js"
    if "$binary" run "$scratch/build/invalid-weak.wasm" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/error"
done
# Capturing a binding is legal before its declaration. Reading or assigning
# through the closure must fail until the declaration has executed.
for operation in '() => x' '() => { x = 1; }' '() => typeof x'; do
    echo "export function main(){ const f = $operation; f(); let x = 42; return x; }" > "$scratch/tdz.js"
    "$binary" compile --out "$scratch/build/" "$scratch/tdz.js"
    if "$binary" run "$scratch/build/tdz.wasm" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/error"
done
echo 'function f(x) { let x=0; return () => x; } export function main(){ return f(4)(); }' > "$scratch/duplicate-parameter.js"
if "$binary" compile --out "$scratch/build/" "$scratch/duplicate-parameter.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -Eq 'redeclares a parameter|a lexical name declared again in its scope' "$scratch/error"
# Empty receivers still validate the callback. Reduce distinguishes an absent
# initial accumulator from an explicitly supplied undefined one.
for js in '[,,].reduce((a,b)=>a+b)' '[].reduceRight((a,b)=>a+b)'; do
    echo "export function main() { $js; return 0; }" > "$scratch/invalid-visitor.js"
    "$binary" compile --out "$scratch/build/" "$scratch/invalid-visitor.js"
    if "$binary" run "$scratch/build/invalid-visitor.wasm" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/error"
done
echo 'function note(){ console.log(17); } function use(v:any){ return v.map(note()); } export function main(){ return use(3); }' > "$scratch/missing-method.ts"
if "$binary" run "$scratch/missing-method.ts" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
test "$(cat "$scratch/output")" = 17
grep -q "uncaught exception" "$scratch/error"
# Invalid callees still evaluate their arguments before failing.
echo 'function note(){ console.log(17); } export function main(){ const f = 2; f(note()); }' > "$scratch/invalid-call.js"
if "$binary" run "$scratch/invalid-call.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
test "$(cat "$scratch/output")" = 17
grep -q "uncaught exception" "$scratch/error"
echo 'export function main() { const a=Object.create(null); const b=Object.create(a); Object.setPrototypeOf(a,b); }' > "$scratch/prototype-cycle.js"
if "$binary" run "$scratch/prototype-cycle.js" > "$scratch/prototype-error" 2>&1; then exit 1; fi
grep -q "uncaught exception" "$scratch/prototype-error"
echo 'export function main(){ return { __proto__:null, "__pr\u006fto__": null }; }' > "$scratch/duplicate-proto.js"
if "$binary" compile --out "$scratch/build/" "$scratch/duplicate-proto.js" > "$scratch/duplicate-result" 2>&1; then exit 1; fi
grep -q -e 'duplicate object literal prototype' -e 'syntax' "$scratch/duplicate-result"
for js in 'Object.setPrototypeOf(Object.prototype,{})' '[].some(1)' 'Reflect.apply(3,null,[])' 'Reflect.apply(()=>0,null,null)' 'Reflect.apply(()=>0,null,"abc")' 'Reflect.apply(()=>0,null,{length:1n})'; do
    echo "export function main(){ try { $js; return 1; } catch(e) { return e.name==='TypeError' ? 0 : 2; }}" > "$scratch/invalid-list.js"
    test "$("$binary" run "$scratch/invalid-list.js")" = 0
done
echo 'export function main(){ return Reflect.apply(()=>1,null,Array(17)); }' > "$scratch/oversized-list.js"
if "$binary" run "$scratch/oversized-list.js" > "$scratch/limit" 2>&1; then exit 1; fi
grep -q 'limit' "$scratch/limit"
for js in 'String(Object.create(null))' 'String({toString:0})' 'String({[Symbol.toPrimitive]:Object.prototype.valueOf})'; do
    echo "export function main() { $js; return 0; }" > "$scratch/invalid-primitive.js"
    "$binary" compile --out "$scratch/build/" "$scratch/invalid-primitive.js"
    if "$binary" run "$scratch/build/invalid-primitive.wasm" > "$scratch/primitive-error" 2>&1; then exit 1; fi
    grep -q 'uncaught exception: TypeError' "$scratch/primitive-error"
done
echo 'export function main() { /x/.test(Symbol()); return 0; }' > "$scratch/invalid-primitive.js"
if "$binary" run "$scratch/invalid-primitive.js" > "$scratch/primitive-error" 2>&1; then exit 1; fi
grep -q "TypeError: Cannot convert a Symbol to a string" "$scratch/primitive-error"
test "$("$binary" run tests/optional-chaining.ts)" = 0
for js in 'v?.x = 1' 'v?.x.y += 1' 'v?.[0] = 2' 'v?.x++' '++v?.x' 'new v?.x()'; do
    printf 'export function main(){let v={x:1}; %s; return 0;}\n' "$js" > "$scratch/invalid-chain.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-chain.js" > "$scratch/chain-error" 2>&1; then exit 1; fi
done
test "$("$binary" run tests/exponentiation.js)" = 0
for ext in js ts; do
    for expr in '-2 ** 2' '+1 ** 2' '2 ** -3 ** 1' '!true ** 2' 'typeof 2 ** 3'; do
        printf 'export function main(){ return %s; }\n' "$expr" > "$scratch/invalid-power.$ext"
        if "$binary" compile --out "$scratch/build/" "$scratch/invalid-power.$ext" > "$scratch/power-error" 2>&1; then exit 1; fi
        grep -Eq "syntax|invalid source" "$scratch/power-error"
    done
done
# Inspect the actual artifact. The second declared field must supply slot 1
# to shape_read, and a union parameter must still perform ordinary lookup.
"$binary" compile --out "$scratch/build/" tests/shape-hints.ts
test "$("$binary" run "$scratch/build/shape-hints.wasm")" = 0
"$binary" disassemble "$scratch/build/shape-hints.wasm" > "$scratch/shape-assembly"
awk '
    $1 == "func" && $3 == "shape_read" { target = $2; found = 1 }
    $1 == "func" && $3 == "value_read_field" { fallback = 1 }
    found && $2 == "call" && $3 == target && slot { hinted = 1 }
    { slot = $2 == "i32.const" && $3 == 1 }
    END { exit !(hinted && fallback) }
' "$scratch/shape-assembly"
# Inspect a literal-only JavaScript function as well as typed parameters:
# both the write and the following read must use the suggested own slot.
cat > "$scratch/shape-literal.js" <<'EOF'
export function main() { const row = {other: 8, score: 0}; row.score = 7; return row.score; }
EOF
"$binary" compile --out "$scratch/build/" "$scratch/shape-literal.js"
test "$("$binary" run "$scratch/build/shape-literal.wasm")" = 7
"$binary" disassemble "$scratch/build/shape-literal.wasm" > "$scratch/shape-literal-assembly"
grep -Eq '^func [0-9]+ shape_write$' "$scratch/shape-literal-assembly"
grep -Eq '^func [0-9]+ shape_read$' "$scratch/shape-literal-assembly"
# Inspect the actual ordinal and guard in each exported function. The
# diamond shares two base fields; the optional score is the fifth slot.
"$binary" compile --out "$scratch/build/" tests/composed-shapes.ts
test "$("$binary" run "$scratch/build/composed-shapes.wasm")" = 0
"$binary" disassemble "$scratch/build/composed-shapes.wasm" > "$scratch/composed-assembly"
awk '
    $1 == "func" { fn = $3; ids[fn] = $2 }
    $2 == "i32.const" { slot = $3 }
    $2 == "call" && $3 == ids["shape_read"] { reads[fn] = reads[fn] slot "," }
    $2 == "call" && $3 == ids["shape_write"] { writes[fn]++ }
    $2 == "call" && $3 == ids["value_read_field"] { generic[fn]++ }
    END { exit !(reads["score"] == "4," && reads["increment"] == "5," &&
        writes["increment"] && writes["update"] && reads["nested"] == "0,1,0," &&
        reads["route"] == "1,1," && reads["optional"] == "4," &&
        reads["channel"] == "1," && generic["cycle"] && !reads["cycle"]) }
' "$scratch/composed-assembly"
"$binary" compile --out "$scratch/build/" tests/nested-shapes.ts
test "$("$binary" run "$scratch/build/nested-shapes.wasm")" = 0
"$binary" disassemble "$scratch/build/nested-shapes.wasm" > "$scratch/nested-assembly"
awk '
    $1 == "func" && $3 == "shape_read" { target = $2; found = 1 }
    $1 == "func" { count = 0 }
    found && $2 == "call" && $3 == target && ++count == 2 { chain = 1 }
    END { exit !chain }
' "$scratch/nested-assembly"
test "$("$binary" run tests/shape-writes.ts)" = 0
test "$("$binary" run tests/generic-shapes.ts)" = 0
for constraint in 'Record<"id" | "age", number>' 'Record<string, number>'; do
    echo "function age<T extends $constraint>(p: T) { return p.age; } export function main() { return age({age: 7}); }" > "$scratch/constraint.ts"
    "$binary" compile --out "$scratch/build/" "$scratch/constraint.ts"
    test "$("$binary" run "$scratch/build/constraint.wasm")" = 7
    "$binary" disassemble "$scratch/build/constraint.wasm" > "$scratch/constraint-assembly"
    case "$constraint" in
        *'"id"'*) grep -Eq '^func [0-9]+ shape_read$' "$scratch/constraint-assembly" ;;
        *) if grep -Eq '^func [0-9]+ shape_read$' "$scratch/constraint-assembly"; then exit 1; fi ;;
    esac
done
test "$("$binary" run tests/assertions.ts)" = 0
# A false assertion cannot convert the argument or select a layout.
echo 'interface Row { cost: number } export function main(v: any) { return (v as Row)!.cost; }' > "$scratch/claim.ts"
echo 'export function main(v: any) { return v.cost; }' > "$scratch/plain.ts"
"$binary" compile --out "$scratch/build/" "$scratch/claim.ts"
"$binary" compile --out "$scratch/build/" "$scratch/plain.ts"
same_code "$scratch/build/claim.wasm" "$scratch/build/plain.wasm"
test "$("$binary" run tests/numeric-coercions.js)" = 0
test "$("$binary" run tests/iteration-results.js)" = 0
# A legacy compiler emitted tag 9 and specialized value/done imports.
test "$("$binary" run tests/images/iterator-result-tags.wasm)" = 0
"$binary" compile --out "$scratch/build/" tests/iterators.ts
test "$("$binary" run "$scratch/build/iterators.wasm")" = 0
for invalid in '-1' '0.5' 'NaN' 'Infinity' '4294967296'; do
    echo "export function main() { const a = []; a.length = $invalid; return 0; }" > "$scratch/length.js"
    "$binary" compile --out "$scratch/build/" "$scratch/length.js"
    if "$binary" run "$scratch/build/length.wasm" > "$scratch/length-output" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/length-output"
done
for js in 'let name = typeof name;' 'let result = typeof (name); let name = 3;'; do
    echo "export function main() { $js return 1; }" > "$scratch/tdz.js"
    "$binary" compile --out "$scratch/build/" "$scratch/tdz.js"
    if "$binary" run "$scratch/build/tdz.wasm" > "$scratch/tdz-result" 2>&1; then exit 1; fi
    grep -q "uncaught exception" "$scratch/tdz-result"
done
"$binary" compile --out "$scratch/build/" tests/sets.js
test "$("$binary" run "$scratch/build/sets.wasm")" = 0
test "$("$binary" run examples/retry)" = 16
test "$("$binary" run examples/retry/index.js)" = 16
cat > "$scratch/expected-bigint" <<'OUTPUT'
-18014398509613055
9007199254806528
0
-1
340282366920938463463374607431768211455
OUTPUT
"$binary" run examples/bigint > "$scratch/actual-bigint"
cmp "$scratch/expected-bigint" "$scratch/actual-bigint"
"$binary" compile --out "$scratch/build/" examples/bigint
"$binary" run "$scratch/build/index.wasm" > "$scratch/actual-bigint"
cmp "$scratch/expected-bigint" "$scratch/actual-bigint"
# Covers signed zero, NaN, empty folds and source-order evaluation of extra arguments.
cat > "$scratch/expected-math" <<'OUTPUT'
0
-Infinity
-Infinity
Infinity
-Infinity
Infinity
-Infinity
1
-12
4503599627370495
-3
8
3
4
1
7
1
7
OUTPUT
"$binary" compile --out "$scratch/build/" tests/math.js
"$binary" run "$scratch/build/math.wasm" > "$scratch/actual-math"
cmp "$scratch/expected-math" "$scratch/actual-math"
"$binary" compile --out "$scratch/build/" tests/math-exact.js
"$binary" run "$scratch/build/math-exact.wasm" > "$scratch/actual-math-exact"
printf '41\n42\n43\n44\n0\n' > "$scratch/expected-math-exact"
cmp "$scratch/expected-math-exact" "$scratch/actual-math-exact"
cat > "$scratch/strings.js" <<'SOURCE'
export function main() {
    console.log("🪲\uD83E\uDEB2\u{1FAB2}");
    console.log("\uD800x\uDC00");
    console.log("\x41\u{000000000042}\q");
    console.log("a\0b\b\v\f");
}
SOURCE
printf '🪲🪲🪲\n�x�\nABq\na\000b\010\013\014\n' > "$scratch/expected-strings"
"$binary" compile --out "$scratch/build/" "$scratch/strings.js"
"$binary" run "$scratch/build/strings.wasm" > "$scratch/actual-strings"
cmp "$scratch/expected-strings" "$scratch/actual-strings"
printf '🪲\n2\n1\n1\n1\n0\n1\n2\nfirst\n�\n0\nABC\nABD\nAB\nABCABC\n6\n1\nABD\n🪲\n1\n55358\n57010\n55358\nNaN\n0\n1\n9\nB\nempty\n' > "$scratch/expected-strings"
"$binary" compile --out "$scratch/build/" tests/strings.ts
"$binary" run "$scratch/build/strings.wasm" > "$scratch/actual-strings"
cmp "$scratch/expected-strings" "$scratch/actual-strings"
for escape in '\01' '\9' '\xGG' '\uDA' '\u{}' '\u{110000}'; do
    printf 'export function main() { console.log("%s"); }\n' "$escape" > "$scratch/invalid-string.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid-string.js" > "$scratch/error" 2>&1; then exit 1; fi
done
# Every printed probe is an observable effect from a selected operand.
cat > "$scratch/expected-choices" <<'OUTPUT'
2
2
2
3
3
-Infinity
-6
-1
5
1
16
41
6
2
6
7
13
8
8
9
10
10
0
0
NaN
0
3
0
5
-Infinity
OUTPUT
"$binary" compile --out "$scratch/build/" tests/conditionals.js
"$binary" run "$scratch/build/conditionals.wasm" > "$scratch/actual-choices"
cmp "$scratch/expected-choices" "$scratch/actual-choices"
printf '%s\n' 'export function main() { return true ? 1 : false; }' > "$scratch/mixed.js"
"$binary" compile --out "$scratch/build/" "$scratch/mixed.js"
test "$("$binary" run "$scratch/build/mixed.wasm")" = 1
"$binary" compile --out "$scratch/build/" tests/tagged.ts
test "$("$binary" run "$scratch/build/tagged.wasm")" = 0
# A known Number removes its fallback and all associated imports, data and relocations.
cat > "$scratch/erased.js" <<'SOURCE'
export function main() {
    return (0 ?? Date.now()) + (2 ?? later()) + (6 ?? (0n || 42n)) + later();
}
function later() { return 4; }
SOURCE
cat > "$scratch/plain.js" <<'SOURCE'
export function main() { return 0 + 2 + 6 + later(); }
function later() { return 4; }
SOURCE
"$binary" compile --out "$scratch/build/" "$scratch/erased.js"
"$binary" compile --out "$scratch/build/" "$scratch/plain.js"
same_functions "$scratch/build/plain.wasm" "$scratch/build/erased.wasm"
test "$("$binary" run "$scratch/build/erased.wasm")" = 12
for expression in '0 ?? 1 || 2' '0 && 1 ?? 2'; do
    echo "export function main() { return $expression; }" > "$scratch/invalid.js"
    if "$binary" compile --out "$scratch/build/" "$scratch/invalid.js" > "$scratch/error" 2>&1; then exit 1; fi
done
# Forward return types across modules are inferred before lowering callers.
mkdir -p "$scratch/managed"
cat > "$scratch/managed/index.js" <<'SOURCE'
import { label } from "./labels.js";
export function main() { return label() + "!"; }
SOURCE
cat > "$scratch/managed/labels.js" <<'SOURCE'
export function label() { return choose(1); }
function choose(value) { const result = value ? "ready" : "waiting"; return result; }
SOURCE
"$binary" compile --out "$scratch/build/" "$scratch/managed"
test "$("$binary" run "$scratch/build/index.wasm")" = '"ready!"'
printf '%s\n' 'export function main() { return value(); } function value() { return -18446744073709551617n; }' > "$scratch/result.js"
test "$("$binary" run "$scratch/result.js")" = '-18446744073709551617'
printf '%s\n' 'export function main() { return null; }' > "$scratch/result.js"
test "$("$binary" run "$scratch/result.js")" = 'null'
printf '%s\n' 'export function main() { return factorial(5); } function factorial(n) { if (n <= 1) { return 1; } return n * factorial(n - 1); }' > "$scratch/result.js"
test "$("$binary" run "$scratch/result.js")" = '120'
# Standalone (module (func (export "main") (result i32)
#   i32.const 5 i32.const 2 i32.shl i32.const 3 i32.xor)).
printf '\000asm\001\000\000\000\001\005\001\140\000\001\177\003\002\001\000\007\010\001\004main\000\000\012\014\001\012\000\101\005\101\002\164\101\003\163\013' > "$scratch/integer.wasm"
test "$("$binary" run "$scratch/integer.wasm")" = 23
# Custom sections may follow code. The loader checks a source tag against
# the declared carrier even when the custom section arrives last.
# Full-width signed LEB128 and malformed tenth-byte validation.
printf '\000\141\163\155\001\000\000\000\001\005\001\140\000\001\176\003\002\001\000\007\010\001\004\155\141\151\156\000\000\012\017\001\015\000\102\377\377\377\377\377\377\377\377\377\000\013' > "$scratch/maximum.wasm"
test "$("$binary" run "$scratch/maximum.wasm")" = 9223372036854775807
"$binary" disassemble "$scratch/maximum.wasm" | grep -q 'i64.const bits=0x7fffffffffffffff'
printf '\000\141\163\155\001\000\000\000\001\005\001\140\000\001\176\003\002\001\000\007\010\001\004\155\141\151\156\000\000\012\017\001\015\000\102\200\200\200\200\200\200\200\200\200\001\013' > "$scratch/oversized.wasm"
if "$binary" disassemble "$scratch/oversized.wasm" >/dev/null 2>&1; then exit 1; fi
cp "$scratch/integer.wasm" "$scratch/wrong-abi.wasm"
printf '\000\024\016tinyscript.abi\002\000\001\000\174' >> "$scratch/wrong-abi.wasm"
if "$binary" disassemble "$scratch/wrong-abi.wasm" >/dev/null 2>&1; then exit 1; fi
cp "$scratch/integer.wasm" "$scratch/late-abi.wasm"
printf '\000\024\016tinyscript.abi\002\000\001\000\002' >> "$scratch/late-abi.wasm"
"$binary" disassemble "$scratch/late-abi.wasm" >/dev/null
# The raw function actually returns 23, which cannot represent null.
if "$binary" run "$scratch/late-abi.wasm" >/dev/null 2>&1; then exit 1; fi
# Preserve 10 below the block, and carry 23 while discarding its sibling 7.
printf '\000asm\001\000\000\000\001\005\001\140\000\001\177\003\002\001\000\007\010\001\004main\000\000\012\026\001\024\000\101\012\002\177\101\007\101\027\101\001\015\000\032\032\101\011\013\152\013' > "$scratch/typed-block.wasm"
test "$("$binary" run "$scratch/typed-block.wasm")" = 33
# The same shape with i32.const 1, i32.const 0, i32.div_s.
printf '\000asm\001\000\000\000\001\005\001\140\000\001\177\003\002\001\000\007\010\001\004main\000\000\012\011\001\007\000\101\001\101\000\155\013' > "$scratch/divide.wasm"
if "$binary" run "$scratch/divide.wasm" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'execution trapped' "$scratch/error"
printf '%s\n' 'export function main(): number { return 12 / 3; }' > "$scratch/typed.ts"
test "$("$binary" run "$scratch/typed.ts")" = 4
cp "$scratch/typed.ts" "$scratch/wrong-dialect.js"
if "$binary" run "$scratch/wrong-dialect.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'syntax error: TypeScript syntax in a JavaScript source' "$scratch/error"
printf '%s\n' 'export function main() { return 1.5 * (3 + 2); }' > "$scratch/number.js"
test "$("$binary" run "$scratch/number.js")" = 7.5
printf '%s\n' 'export function main() { const n = 1; n = 2; return n; }' > "$scratch/invalid.js"
if "$binary" run "$scratch/invalid.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'uncaught exception' "$scratch/error"
test "$("$binary" run tests/immutable-bindings.js)" = 0
printf '%s' '\000asm\001\000' > "$scratch/invalid.wasm"
if "$binary" run "$scratch/invalid.wasm" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'invalid or unsupported WebAssembly image' "$scratch/error"
"$binary" help | grep -q '^Usage:'
test "$("$binary" run examples/order-id -- ORD-314)" = valid
test "$("$binary" run examples/order-id -- INV-999)" = valid
test "$("$binary" run examples/order-id -- INV-31)" = invalid
test "$("$binary" run examples/order-id -- ORD-00é)" = invalid
test "$("$binary" run examples/order-id -- 'ORD-314
')" = invalid
"$binary" compile --out "$scratch/build/" examples/order-id
test "$("$binary" run "$scratch/build/index.wasm" -- INV-123)" = valid
mkdir "$scratch/graph"
mkdir "$scratch/graph/policy"
printf '%s\n' 'import { delay } from "./policy/retry.ts"; export function main() { return delay(); }' > "$scratch/graph/index.js"
printf '%s\n' 'import { base } from "./base.ts"; export function delay(): number { return base() * 3; }' > "$scratch/graph/policy/retry.ts"
printf '%s\n' 'export function base(): number { return 4; }' > "$scratch/graph/policy/base.ts"
index=0
while test "$index" -lt 260; do
    printf '%s\n' 'export class FutureSyntax { #field = 1; }' > "$scratch/graph/unrelated-$index.js"
    index=$((index + 1))
done
test "$("$binary" run "$scratch/graph")" = 12
test "$("$binary" run "$scratch/graph/index.js")" = 12
mv "$scratch/graph/policy/base.ts" "$scratch/graph/policy/unused.ts"
if "$binary" run "$scratch/graph" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: policy/retry.ts:1:22: could not read imported source policy/base.ts$' "$scratch/error"
# A Script (--script) is not a module: its declarations are the global object's, this is the
# global object, and it holds no export declaration (d-test262-scripts).
printf '%s\n' 'var shared = 3; function twice() { return this === undefined ? shared * 2 : 0; }' \
    'console.log(this === globalThis && globalThis.shared === 3 ? twice() : 0);' > "$scratch/script.js"
test "$("$binary" run --script "$scratch/script.js")" = 6
test "$("$binary" run "$scratch/script.js")" = 0
# A Script's own top-level function, named in a nested function, is the global binding itself.
printf '%s\n' 'function a() {} a.f = function () { return 7; };' \
    'function h() { return a === globalThis.a ? a.f() : 0; }' 'console.log(h());' > "$scratch/script-identity.js"
test "$("$binary" run --script "$scratch/script-identity.js")" = 7
# An AwaitExpression's early errors are syntax errors, not profile gaps.
# yield and await are early errors in a generator's or async function's parameters; an async
# arrow nested in a default awaits in its own body.
for source in '(async function* (total = await 1) {});' '(function* (total = yield) {});' 'async (total = await 1) => total;'; do
    printf '%s\n' "$source" > "$scratch/suspended-parameter.js"
    if "$binary" run --script "$scratch/suspended-parameter.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q "^tinyscript: suspended-parameter.js:1:[0-9]*: syntax error: [a-z]* in a function's parameters" "$scratch/error"
done
printf '%s\n' '(async function (charge = async () => await 1) {}); console.log("ok");' > "$scratch/nested-await.js"
test "$("$binary" run --script "$scratch/nested-await.js")" = ok
# Strict code binds neither eval nor arguments, even in a function that never runs.
for source in '(async function* eval() {});' '(function (arguments) {});' 'class eval {}' 'try {} catch (eval) {}'; do
    printf '%s\n' "$source" > "$scratch/strict-names.js"
    if "$binary" run --script "$scratch/strict-names.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -qx 'tinyscript: strict-names.js:1:[0-9]*: syntax error: Unexpected eval or arguments in strict mode' "$scratch/error"
done
# A function expression's own name is immutable: assigning it throws, in every kind of function.
printf 'var settle = async function* charge() { charge = 1; };\nsettle().next().catch((error) => console.log(error.name));\n' > "$scratch/self-assign.js"
test "$("$binary" run "$scratch/self-assign.js")" = TypeError
# super.x only where a home object is: a method, a field's initializer, a static block.
for source in '(function () { super.total; });' '(async function* (a = super.total) {});' 'class C { [super.total]() {} }'; do
    printf '%s\n' "$source" > "$scratch/super-property.js"
    if "$binary" run --script "$scratch/super-property.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -qx "tinyscript: super-property.js:1:[0-9]*: syntax error: 'super' keyword unexpected here" "$scratch/error"
done
# An escaped await (\u0061wait) is await: reserved in async code as await is.
printf '%s\n' 'async function *drain() { var \u0061wait; }' > "$scratch/escaped-await.js"
if "$binary" run --script "$scratch/escaped-await.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: escaped-await.js:1:[0-9]*: syntax error: ' "$scratch/error"
# A rest parameter ends its list: a comma after it is an early error, in every kind of function.
for source in 'function f(...a,) {}' 'var g = async function*(...a,) {};' '(...a,) => 1;' 'class C { m(...a,) {} }'; do
    printf '%s\n' "$source" > "$scratch/rest-comma.js"
    if "$binary" run "$scratch/rest-comma.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -qx 'tinyscript: rest-comma.js:1:[0-9]*: syntax error: a rest parameter must be last, with no comma after it' "$scratch/error"
done
for source in 'await;' 'new await 1;' '(await 1) = 1;' 'async function f() { (await 1) += 1; }' \
    'aw\\u0061it 1;'; do
    printf "$source"'\n' > "$scratch/await.js"
    if "$binary" run "$scratch/await.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q '^tinyscript: await.js:[0-9]*:[0-9]*: syntax error: ' "$scratch/error"
done
# await is an identifier in a Script outside async code, reserved in a module, an async
# function's parameters and a class static block.
test "$("$binary" run --script tests/await-script.js)" = 4
for source in 'let await = 1;' 'async function f(await) {}' 'class C { static { let await; } }' \
    'var o = { async m() { await: ; } };' 'class C { async m() { var await; } }' 'var o = { async *m() { await: ; } };'; do
    printf '%s\n' "$source" > "$scratch/await-binding.js"
    if "$binary" run --script "$scratch/await-binding.js" > "$scratch/error" 2>&1 && test "$source" != 'let await = 1;'; then exit 1; fi
    if "$binary" run "$scratch/await-binding.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q '^tinyscript: await-binding.js:1:[0-9]*: syntax error: ' "$scratch/error"
done
# A write to an undeclared name throws its ReferenceError at the name, not at an earlier site.
printf '%s\n' 'function f() {' '  console.log(1);' '  undeclared = 3;' '}' 'f();' > "$scratch/global-write.js"
if "$binary" run --script "$scratch/global-write.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^    at global-write.js:3:3$' "$scratch/error"
# A module's namespace object (import * as), a module function used as an object, and an
# import or export below the top level (an early error).
mkdir -p "$scratch/namespace"
printf '%s\n' 'export const a = 1;' 'export function b() { return 2; }' > "$scratch/namespace/lib.js"
printf '%s\n' 'import * as ns from "./lib.js";' 'function f(v) { return f.helper(v); }' \
    'f.helper = function (v) { return v + ns.a + ns.b(); };' \
    'console.log(f(1), Object.keys(ns).join(), f.name);' > "$scratch/namespace/index.js"
test "$("$binary" run "$scratch/namespace/index.js")" = '4 a,b f'
printf '%s\n' 'export function main() {' '  { export const x = 1; }' '}' > "$scratch/nested-export.js"
if "$binary" run "$scratch/nested-export.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: nested-export.js:2:5: syntax error: ' "$scratch/error"
# A JSON module (with { type: "json" }), export * as a name, and an import of a missing export
# (a SyntaxError at its specifier).
printf '%s\n' '{"total": 41, "items": ["a\"b"]}' > "$scratch/namespace/order.json"
printf '%s\n' 'import order from "./order.json" with { type: "json" };' 'export * as lib from "./lib.js";' \
    'import { lib } from "./json.js";' 'console.log(order.total + lib.a, order.items[0]);' > "$scratch/namespace/json.js"
test "$("$binary" run "$scratch/namespace/json.js")" = '42 a"b'
printf '%s\n' '{total: 1}' > "$scratch/namespace/bad.json"
printf '%s\n' 'import bad from "./bad.json" with { type: "json" };' > "$scratch/namespace/bad-json.js"
if "$binary" run "$scratch/namespace/bad-json.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: bad-json.js:1:17: syntax error: ' "$scratch/error"
printf '%s\n' 'import { missing } from "./lib.js";' > "$scratch/namespace/missing.js"
if "$binary" run "$scratch/namespace/missing.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: missing.js:1:10: syntax error: import does not name an exported binding$' "$scratch/error"
# import(): the module is evaluated when the import() runs, in a job, its dependencies first and once;
# an evaluation that threw rejects again with its error. export default name, and a default
# anonymous function named default.
mkdir -p "$scratch/dynamic"
printf '%s\n' 'console.log("ledger");' 'export let entries = 0;' 'export function post() { return ++entries; }' > "$scratch/dynamic/ledger.js"
printf '%s\n' 'import { post } from "./ledger.js";' 'console.log("invoice", post());' 'const total = 42;' \
    'export default total;' 'export const render = (function () { return 1; });' > "$scratch/dynamic/invoice.js"
printf '%s\n' 'console.log("refund");' 'throw new Error("refund declined");' > "$scratch/dynamic/refund.js"
printf '%s\n' 'export default (function () {});' > "$scratch/dynamic/handler.js"
cat > "$scratch/dynamic/index.js" <<'JS'
console.log("start");
const first = import("./invoice.js");
console.log("end");
first.then((invoice) => import("./invoice.js").then((again) => {
  console.log(invoice === again, invoice.default, invoice.render());
  return import("./handler.js");
})).then((handler) => {
  console.log(handler.default.name);
  return import("./refund.js");
}).catch((error) => {
  console.log(error.message);
  return import("./refund.js");
}).catch((error) => console.log("again", error.message));
JS
test "$("$binary" run "$scratch/dynamic/index.js")" = 'start
end
ledger
invoice 1
true 42 1
default
refund
refund declined
again refund declined'
test "$("$binary" run --script "$scratch/dynamic/index.js")" = "$("$binary" run "$scratch/dynamic/index.js")"
# import()'s options: { with: { type: "json" } } loads a JSON module; options that are no object, a
# with that is none, a value that is no string or an unsupported key reject with a TypeError.
printf '%s\n' '{"currency": "EUR"}' > "$scratch/dynamic/settings.json"
cat > "$scratch/dynamic/options.js" <<'JS'
const rejected = (options) => import("./ledger.js", options).then(() => "fulfilled", (error) => error.name);
Promise.all([rejected(3), rejected({ with: 1 }), rejected({ with: { region: 1 } }), rejected({ with: { region: "eu" } }),
  import("./settings.json", { with: { type: "json" } }).then((settings) => settings.default.currency)])
  .then((results) => console.log(results.join()));
JS
test "$("$binary" run "$scratch/dynamic/options.js")" = 'TypeError,TypeError,TypeError,TypeError,EUR'
# An assignment to an import evaluates its value, then throws a TypeError; new.target and super at a
# module's top level are early errors.
cat > "$scratch/dynamic/assign.js" <<'JS'
import { entries } from "./ledger.js";
import * as ledger from "./ledger.js";
const log = [];
try { entries = (log.push("value"), 5); } catch (error) { log.push(error.name); }
try { ledger = null; } catch (error) { log.push(error.name); }
try { entries += { valueOf() { log.push("valueOf"); return 1; } }; } catch (error) { log.push(error.name); }
console.log(log.join(), entries);
JS
test "$("$binary" run "$scratch/dynamic/assign.js")" = 'ledger
value,TypeError,TypeError,valueOf,TypeError 0'
for source in 'new.target;' 'const f = () => super.total;'; do
    printf '%s\n' "$source" > "$scratch/dynamic/misplaced.js"
    if "$binary" run "$scratch/dynamic/misplaced.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q '^tinyscript: misplaced.js:1:[0-9]*: syntax error: ' "$scratch/error"
done
# An import() of a module the program does not have rejects when it runs, and leaves later
# import()s of other modules working.
cat > "$scratch/dynamic/missing.js" <<'JS'
import("./archive.js").then(() => "fulfilled", (error) => error.name)
  .then((outcome) => import("./settings.json", { with: { type: "json" } }).then((s) => console.log(outcome, s.default.currency)));
JS
test "$("$binary" run "$scratch/dynamic/missing.js")" = 'TypeError EUR'
# A specifier that steps up with ../ from its importer's folder; above the entry's folder is refused.
mkdir -p "$scratch/dynamic/billing"
printf '%s\n' 'import { post } from "../ledger.js";' 'export const charge = () => post();' > "$scratch/dynamic/billing/charge.js"
printf '%s\n' 'import { charge } from "./billing/charge.js";' 'console.log(charge());' > "$scratch/dynamic/climb.js"
test "$("$binary" run "$scratch/dynamic/climb.js")" = 'ledger
1'
printf '%s\n' 'import { post } from "../ledger.js";' > "$scratch/dynamic/billing/above.js"
if "$binary" run "$scratch/dynamic/billing/above.js" > "$scratch/error" 2>&1; then exit 1; fi
# An import() of a module that does not link rejects with a SyntaxError and evaluates nothing of it;
# later import()s still run.
printf '%s\n' 'console.log("refund evaluated");' 'import { missing } from "./ledger.js";' 'export const amount = () => missing;' \
    > "$scratch/dynamic/refund-link.js"
cat > "$scratch/dynamic/link.js" <<'JS'
import("./refund-link.js").then(() => "fulfilled", (error) => error.name)
  .then((outcome) => import("./settings.json", { with: { type: "json" } }).then((s) => console.log(outcome, s.default.currency)));
JS
test "$("$binary" run "$scratch/dynamic/link.js")" = 'SyntaxError EUR'
# A JSON module nested deeper than any fixed stack (300 arrays) is read whole (d-no-arbitrary-limits).
awk 'BEGIN { for (i = 0; i < 300; i++) printf "["; printf "1"; for (i = 0; i < 300; i++) printf "]"; print "" }' \
    > "$scratch/dynamic/nested.json"
printf '%s\n' 'import nested from "./nested.json" with { type: "json" };' 'let depth = 0, value = nested;' \
    'while (Array.isArray(value)) { value = value[0]; depth++; }' 'console.log(depth, value);' > "$scratch/dynamic/nested.js"
test "$("$binary" run "$scratch/dynamic/nested.js")" = '300 1'
# Re-exports followed through any number of modules: a chain of 150, and 100 export * lists (no fixed step count).
mkdir -p "$scratch/chain"
echo 'export const rate = 7;' > "$scratch/chain/m0.js"
for i in $(seq 1 150); do echo "export { rate } from \"./m$((i - 1)).js\";" > "$scratch/chain/m$i.js"; done
for i in $(seq 1 100); do echo "export const tax$i = $i;" > "$scratch/chain/s$i.js"; echo "export * from \"./s$i.js\";"; done > "$scratch/chain/star.js"
printf '%s\n' 'import { rate } from "./m150.js";' 'import { tax99, tax1 } from "./star.js";' 'console.log(rate, tax99, tax1);' > "$scratch/chain/main.js"
test "$("$binary" run "$scratch/chain/main.js")" = '7 99 1'
# import('') names no module: it rejects when it runs, as a host's loader does; new import(x) is a SyntaxError.
printf '%s\n' 'import("").then(() => console.log("loaded"), (error) => console.log(error.name));' > "$scratch/dynamic/empty-specifier.js"
test "$("$binary" run "$scratch/dynamic/empty-specifier.js")" = TypeError
printf '%s\n' 'const make = () => new import("./ledger.js");' > "$scratch/dynamic/new-import.js"
if "$binary" run "$scratch/dynamic/new-import.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: new-import.js:1:24: syntax error: new cannot take an import() call$' "$scratch/error"
# An export name with \u escapes is the name it spells.
printf '%s\n' 'export const rate = 5;' 'export { rate as \u03bc };' > "$scratch/chain/escaped.js"
printf '%s\n' 'import * as ns from "./escaped.js";' 'import { μ } from "./escaped.js";' 'console.log(μ, Object.keys(ns).join(","));' > "$scratch/chain/unescaped.js"
test "$("$binary" run "$scratch/chain/unescaped.js")" = '5 rate,μ'
# A module function whose name is written is a mutable binding (d-module-function-binding), set before
# any module runs: an importer in a cycle calls it before its module's top level has run (Node's output).
mkdir -p "$scratch/rebound"
printf '%s\n' 'export default function fn() {' '  fn = 2;' '  return 1;' '}' > "$scratch/rebound/fixture.js"
printf '%s\n' 'import { charge } from "./b.js";' 'export const early = charge();' > "$scratch/rebound/a.js"
printf '%s\n' 'import { early } from "./a.js";' 'export function charge() { charge = null; return "charged early"; }' > "$scratch/rebound/b.js"
cat > "$scratch/rebound/main.js" <<'JS'
import fn from "./fixture.js";
import * as ns from "./fixture.js";
import { early } from "./a.js";
let count = 0;
function counter() { count++; counter = () => "replaced"; return count; }
console.log(early, typeof fn, fn(), fn, ns.default, counter(), counter());
JS
test "$("$binary" run "$scratch/rebound/main.js")" = 'charged early function 1 2 2 1 replaced'
# # specifiers through package.json's imports field (its conditions matched as import, then default;
# a pattern's *); the CLI's root is the nearest package.json's folder, so a module below it sees it.
mkdir -p "$scratch/package/src/checkout" "$scratch/package/src/taxes"
cat > "$scratch/package/package.json" <<'JSON'
{"name": "shop", "imports": {"#is-development": {"development": "./src/true.js", "default": "./src/false.js"},
 "#taxes/*": "./src/taxes/*.js", "#vendor": "lodash"}}
JSON
printf '%s\n' 'export default false;' > "$scratch/package/src/false.js"
printf '%s\n' 'export const rate = 0.2;' > "$scratch/package/src/taxes/vat.js"
printf '%s\n' 'import development from "#is-development";' 'import { rate } from "#taxes/vat";' \
    'console.log(development, rate);' > "$scratch/package/src/checkout/total.js"
test "$("$binary" run "$scratch/package/src/checkout/total.js")" = 'false 0.2'
printf '%s\n' 'import vendor from "#vendor";' > "$scratch/package/src/checkout/vendor.js"
if "$binary" run "$scratch/package/src/checkout/vendor.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: src/checkout/vendor.js:1:20: outside the supported profile: ' "$scratch/error"
# Bare specifiers as Node's ES module resolution reads them (d-bare-specifiers): node_modules in the
# importer's folder or above it; exports with conditions (import, then default) and * patterns, else main;
# a package imports itself by its own name; node: and Node's built-in modules are refused.
mkdir -p "$scratch/store/src/orders" "$scratch/store/node_modules/@payments/card/dist/methods" \
    "$scratch/store/node_modules/ledger/lib"
printf '%s\n' '{"name": "store", "type": "module", "exports": {".": "./src/index.js"}}' > "$scratch/store/package.json"
printf '%s\n' 'export const storeName = "store";' > "$scratch/store/src/index.js"
cat > "$scratch/store/node_modules/@payments/card/package.json" <<'JSON'
{"name": "@payments/card", "exports": {".": {"types": "./dist/index.d.ts", "require": "./dist/index.cjs",
 "import": "./dist/index.js"}, "./methods/*": {"default": "./dist/methods/*.js"}, "./package.json": "./package.json"}}
JSON
printf '%s\n' 'import { post } from "ledger";' 'export const charge = (amount) => post(amount);' \
    > "$scratch/store/node_modules/@payments/card/dist/index.js"
printf '%s\n' 'export const name = "visa";' > "$scratch/store/node_modules/@payments/card/dist/methods/visa.js"
printf '%s\n' 'export const hidden = 1;' > "$scratch/store/node_modules/@payments/card/dist/hidden.js"
printf '%s\n' '{"name": "ledger", "main": "lib/main.js"}' > "$scratch/store/node_modules/ledger/package.json"
printf '%s\n' 'export const post = (amount) => "posted " + amount;' > "$scratch/store/node_modules/ledger/lib/main.js"
printf '%s\n' 'export const balance = 0;' > "$scratch/store/node_modules/ledger/lib/balance.js"
cat > "$scratch/store/src/orders/checkout.js" <<'JS'
import { charge } from "@payments/card";
import { name } from "@payments/card/methods/visa";
import { balance } from "ledger/lib/balance.js";
import { storeName } from "store";
console.log(charge(12), name, balance, storeName);
import("@payments/card/hidden").then(() => "fulfilled", (error) => error.name).then((outcome) => console.log(outcome));
JS
test "$("$binary" run "$scratch/store/src/orders/checkout.js")" = 'posted 12 visa 0 store
TypeError'
printf '%s\n' 'import { hidden } from "@payments/card/hidden";' > "$scratch/store/src/orders/hidden.js"
if "$binary" run "$scratch/store/src/orders/hidden.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q "^tinyscript: src/orders/hidden.js:1:24: outside the supported profile: the package's exports field maps no target" "$scratch/error"
printf '%s\n' 'import { readFile } from "node:fs";' > "$scratch/store/src/orders/node.js"
if "$binary" run "$scratch/store/src/orders/node.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: src/orders/node.js:1:26: outside the supported profile: a node: or URL specifier' "$scratch/error"
printf '%s\n' 'import { join } from "path";' > "$scratch/store/src/orders/builtin.js"
if "$binary" run "$scratch/store/src/orders/builtin.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: src/orders/builtin.js:1:22: outside the supported profile: a Node built-in module' "$scratch/error"
printf '%s\n' 'import("node:crypto").then(() => "node", (error) => error.name).then((outcome) => console.log(outcome));' > "$scratch/store/src/orders/crypto.js"
test "$("$binary" run "$scratch/store/src/orders/crypto.js")" = TypeError
printf '%s\n' 'import { refund } from "refunds";' > "$scratch/store/src/orders/missing.js"
if "$binary" run "$scratch/store/src/orders/missing.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: src/orders/missing.js:1:24: outside the supported profile: no package of this name' "$scratch/error"
# A TypeScript importer's relative specifiers as tsc's moduleResolution "bundler" reads them
# (d-typescript-specifiers): .ts, .js, /index.ts, /index.js for an extensionless one, and .ts for a
# missing .js; a JavaScript importer's stay exact.
mkdir -p "$scratch/bundler/billing"
printf '%s\n' 'export const fee = 2;' > "$scratch/bundler/fees.ts"
printf '%s\n' 'export const tax = 3;' > "$scratch/bundler/billing/index.ts"
printf '%s\n' 'export const late = 4;' > "$scratch/bundler/late.ts"
printf '%s\n' 'export const legacy = 5;' > "$scratch/bundler/legacy.js"
printf '%s\n' 'import { fee } from "./fees";' 'import { tax } from "./billing";' 'import { late } from "./late.js";' \
    'import { legacy } from "./legacy";' 'console.log(fee + tax + late + legacy);' > "$scratch/bundler/invoice.ts"
test "$("$binary" run "$scratch/bundler/invoice.ts")" = 14
printf '%s\n' 'import { fee } from "./fees";' > "$scratch/bundler/exact.js"
if "$binary" run "$scratch/bundler/exact.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: exact.js:1:21: could not read imported source fees$' "$scratch/error"
# A TypeScript module's import of a name a JavaScript module lacks is a type's, as tsc elides it; into a
# TypeScript module, whose types are known, it must name an export.
printf '%s\n' 'export const total = 3;' > "$scratch/bundler/ledger.js"
printf '%s\n' 'import { Ledger, total } from "./ledger.js";' 'const entry: Ledger = { total };' 'console.log(entry.total);' \
    > "$scratch/bundler/typed.ts"
test "$("$binary" run "$scratch/bundler/typed.ts")" = 3
printf '%s\n' 'import { Missing } from "./fees";' > "$scratch/bundler/missing.ts"
if "$binary" run "$scratch/bundler/missing.ts" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: missing.ts:1:10: syntax error: import does not name an exported binding$' "$scratch/error"
# CommonJS modules as Node interoperates with them (d-commonjs-interop): a .cjs, or a .js under a
# package whose type is not module that has no ES module syntax and uses a CommonJS name, runs once
# in Node's function wrapper. require of a literal resolves as Node's require (X, X.js, X/index.js,
# JSON); an ES importer gets module.exports as default and the names cjs-module-lexer finds.
mkdir -p "$scratch/commonjs/node_modules/receipts/lib" "$scratch/commonjs/esm"
printf '%s\n' '{"name": "till"}' > "$scratch/commonjs/package.json"
printf '%s\n' '{"name": "receipts", "main": "lib/index.js"}' > "$scratch/commonjs/node_modules/receipts/package.json"
printf '%s\n' '{"currency": "EUR"}' > "$scratch/commonjs/node_modules/receipts/lib/settings.json"
cat > "$scratch/commonjs/node_modules/receipts/lib/format.js" <<'JS'
"use strict";
Object.defineProperty(exports, "__esModule", { value: true });
exports.format = void 0;
const settings = require("./settings.json");
exports.format = (amount) => amount.toFixed(2) + " " + settings.currency;
JS
cat > "$scratch/commonjs/node_modules/receipts/lib/index.js" <<'JS'
"use strict";
var __exportStar = (this && this.__exportStar) || function (m, exports) {
    for (var p in m) if (p !== "default" && !Object.prototype.hasOwnProperty.call(exports, p)) exports[p] = m[p];
};
Object.defineProperty(exports, "Receipt", { enumerable: true, get: function () { return Receipt; } });
class Receipt { constructor(total) { this.total = total; } }
__exportStar(require("./format"), exports);
exports.wrapped = this === module.exports && typeof __filename === "string";
JS
cat > "$scratch/commonjs/checkout.mjs" <<'JS'
import receipts, { Receipt, format, wrapped } from "receipts";
console.log(format(new Receipt(12).total), wrapped, receipts.format === format, Object.keys(receipts).sort().join(","));
JS
test "$("$binary" run "$scratch/commonjs/checkout.mjs")" = '12.00 EUR true true Receipt,format,wrapped'
cat > "$scratch/commonjs/refund.cjs" <<'JS'
const { format } = require("receipts");
module.exports = { refund: format(-3) };
console.log(module.exports.refund);
JS
test "$("$binary" run "$scratch/commonjs/refund.cjs")" = '-3.00 EUR'
# A throw in a CommonJS module points into its own text.
printf '%s\n' '"use strict";' 'exports.fail = () => {' '  throw new RangeError("declined");' '};' > "$scratch/commonjs/decline.cjs"
printf '%s\n' 'import { fail } from "./decline.cjs";' 'fail();' > "$scratch/commonjs/decline.mjs"
if "$binary" run "$scratch/commonjs/decline.mjs" 2> "$scratch/error"; then exit 1; fi
grep -q 'at decline.cjs:3:' "$scratch/error"
printf '%s\n' 'const name = "./format";' 'module.exports = require(name);' > "$scratch/commonjs/computed.cjs"
if "$binary" run "$scratch/commonjs/computed.cjs" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: computed.cjs:2:18: outside the supported profile: a require whose specifier is not a string literal' "$scratch/error"
# Under "type": "module" a .js is an ES module, so module is an undeclared name, as in Node.
printf '%s\n' '{"type": "module"}' > "$scratch/commonjs/esm/package.json"
printf '%s\n' 'try { module.exports = 1; } catch (error) { console.log(error.name); }' > "$scratch/commonjs/esm/typed.js"
test "$("$binary" run "$scratch/commonjs/esm/typed.js")" = ReferenceError
# An early error in a module only an import() reaches rejects that import() with a SyntaxError; a
# static import of the same module is the program's SyntaxError.
printf '%s\n' 'var refund; function refund() {}' > "$scratch/dynamic/refund-early.js"
cat > "$scratch/dynamic/early.js" <<'JS'
import("./refund-early.js").then(() => "fulfilled", (error) => error.name).then((outcome) => console.log(outcome));
JS
test "$("$binary" run "$scratch/dynamic/early.js")" = 'SyntaxError'
printf '%s\n' 'import "./refund-early.js";' > "$scratch/dynamic/early-static.js"
if "$binary" run "$scratch/dynamic/early-static.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: refund-early.js:1:[0-9]*: syntax error: duplicate declaration$' "$scratch/error"
printf '%s\n' 'import();' > "$scratch/dynamic/empty.js"
if "$binary" run "$scratch/dynamic/empty.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q '^tinyscript: empty.js:1:1: syntax error: ' "$scratch/error"
printf '%s\n' 'export default null;' > "$scratch/script-export.js"
if "$binary" run --script "$scratch/script-export.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'script-export.js:1:1: syntax error: ' "$scratch/error"
printf '%s\n' 'export function main() { if (false) { return 12; } }' > "$scratch/bad-return.js"
test -z "$("$binary" run "$scratch/bad-return.js")"
printf '%s\n' 'export function main(): number { if (false) { return 12; } }' > "$scratch/typed-return.ts"
if "$binary" run "$scratch/typed-return.ts" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'all normal paths' "$scratch/error"
cat > "$scratch/for.js" <<'SOURCE'
export function main() {
  let total = 0;
  for (let index = 0; index < 8; index++) {
    if (index === 2 || index === 4) {
      continue;
    }
    if (index === 7) {
      break;
    }
    total += index;
  }
  return total;
}
SOURCE
test "$("$binary" run "$scratch/for.js")" = 15
cat > "$scratch/host.js" <<'SOURCE'
import {request} from "tinyscript:host";
request("console.write", ["queue ready"]);
export function main() { return typeof request("clock.now", []); }
SOURCE
"$binary" compile --out "$scratch/build/host.wasm" "$scratch/host.js"
test "$("$binary" run --raw "$scratch/build/host.wasm")" = "queue ready
number"
# An async main's promise (ta_tinyscript_read_settled): a fulfilled primitive is printed, a
# rejection is an uncaught exception, one that never settles fails; a fulfilled object prints as JSON.
printf 'export async function main() { console.log("charged"); return 0; }\n' > "$scratch/async-main.js"
test "$("$binary" run "$scratch/async-main.js")" = "charged
0"
printf 'export async function main() { await null; throw new RangeError("declined"); }\n' > "$scratch/async-rejected.js"
if "$binary" run "$scratch/async-rejected.js" 2> "$scratch/error"; then exit 1; fi
grep -qx "tinyscript: uncaught exception in main's promise: RangeError: declined" "$scratch/error"
printf 'export function main() { return new Promise(() => {}); }\n' > "$scratch/async-pending.js"
if "$binary" run "$scratch/async-pending.js" 2> "$scratch/error"; then exit 1; fi
grep -qx "tinyscript: main's promise did not settle" "$scratch/error"
printf 'export async function main() { await null; return {total: 3, lines: ["a"]}; }\n' > "$scratch/async-object.js"
test "$("$binary" run "$scratch/async-object.js")" = '{"total":3,"lines":["a"]}'
test "$("$binary" run --flat "$scratch/async-object.js")" = 'total = 3
lines.0 = "a"'
printf 'export async function main() { return {charge() {}}; }\n' > "$scratch/async-function.js"
if "$binary" run "$scratch/async-function.js" 2> "$scratch/error"; then exit 1; fi
grep -q "main's promise fulfilled with a value that is not data" "$scratch/error"
# main's result as JSON (JSON.stringify's text where it has one), --raw and --flat (d-cli-results).
cat > "$scratch/result-order.js" <<'SOURCE'
export function main() {
    return { id: "ORD-1", lines: [{ sku: "a\"b\n", qty: 2 }, { sku: "é😀", qty: 0.5 }], empty: {}, none: [],
        gone: undefined, specials: [undefined, null, NaN, Infinity, -Infinity, -0, 1e21], paid: true,
        "x.y": 1, "": 2, $ok: 3, nested: { list: [[1], []] } };
}
SOURCE
test "$("$binary" run "$scratch/result-order.js")" = '{"id":"ORD-1","lines":[{"sku":"a\"b\n","qty":2},{"sku":"é😀","qty":0.5}],"empty":{},"none":[],"specials":[null,null,null,null,null,0,1e+21],"paid":true,"x.y":1,"":2,"$ok":3,"nested":{"list":[[1],[]]}}'
test "$("$binary" run --flat "$scratch/result-order.js")" = 'id = "ORD-1"
lines.0.sku = "a\"b\n"
lines.0.qty = 2
lines.1.sku = "é😀"
lines.1.qty = 0.5
empty = {}
none = []
specials.0 = null
specials.1 = null
specials.2 = null
specials.3 = null
specials.4 = null
specials.5 = 0
specials.6 = 1e+21
paid = true
["x.y"] = 1
[""] = 2
$ok = 3
nested.list.0.0 = 1
nested.list.1 = []'
test "$("$binary" run --flat --raw "$scratch/result-order.js" | head -2)" = 'id = ORD-1
lines.0.sku = a"b'
printf 'export function main() { return {total: 12345678901234567890123n, refund: -5n}; }\n' > "$scratch/result-bigint.js"
test "$("$binary" run "$scratch/result-bigint.js")" = '{"total":12345678901234567890123,"refund":-5}'
printf 'export function main() { return "say \\"hi\\"\\n"; }\n' > "$scratch/result-string.js"
test "$("$binary" run "$scratch/result-string.js")" = '"say \"hi\"\n"'
test "$("$binary" run --raw "$scratch/result-string.js")" = 'say "hi"'
test "$("$binary" run --flat "$scratch/result-string.js")" = '"say \"hi\"\n"'
printf 'export function main() { return undefined; }\n' > "$scratch/result-undefined.js"
test -z "$("$binary" run "$scratch/result-undefined.js")"
for result in '[1, () => 2]' '{handler: Symbol("charge")}' '(() => { const cart = []; cart.push(cart); return cart; })()'; do
    printf 'export function main() { return %s; }\n' "$result" > "$scratch/result-refused.js"
    if "$binary" run "$scratch/result-refused.js" > "$scratch/output" 2> "$scratch/error"; then exit 1; fi
    test ! -s "$scratch/output"
    grep -q "main's result is not data" "$scratch/error"
done
# A function compiled at run time from tinyscript:compiler is called.
printf 'import {compile} from "tinyscript:compiler";\nconst rate = compile("price, quantity", "return price * quantity;");\nconsole.log(rate(21, 2));\n' > "$scratch/compiled.js"
test "$("$binary" run "$scratch/compiled.js")" = 42
test "$("$binary" run tests/switch.js)" = 0
"$binary" compile --out "$scratch/build/switch.wasm" tests/switch.js
"$binary" disassemble "$scratch/build/switch.wasm" > "$scratch/assembly"
grep -q 'br_table .*default->' "$scratch/assembly"
# An uncaught exception prints its name, message, file, line and column: here an uncaught TypeError
# from a missing method, at the method's name, from source and from a compiled image.
cat > "$scratch/settle.ts" <<'SOURCE'
const order = { id: 7, total: 12 };
function settle(o: any) {
    return o.charge(o.total);
}
export function main() { return settle(order); }
SOURCE
"$binary" compile --out "$scratch/build/" "$scratch/settle.ts"
for program in "$scratch/settle.ts" "$scratch/build/settle.wasm"; do
    if "$binary" run "$program" 2> "$scratch/uncaught"; then exit 1; fi
    test "$(cat "$scratch/uncaught")" = 'tinyscript: uncaught exception: TypeError: Value is not callable
    at settle.ts:3:14'
done
# A rethrow keeps where the error was first thrown; a thrown string prints as it is.
cat > "$scratch/limit.js" <<'SOURCE'
function check(items) {
    if (items > 3) throw new RangeError("too many items: " + items);
    return items;
}
export function main() {
    try { return check(9); } finally { console.log("released"); }
}
SOURCE
if "$binary" run "$scratch/limit.js" > /dev/null 2> "$scratch/uncaught"; then exit 1; fi
test "$(cat "$scratch/uncaught")" = 'tinyscript: uncaught exception: RangeError: too many items: 9
    at limit.js:2:20'
echo 'export function main() { throw "declined"; }' > "$scratch/declined.js"
if "$binary" run "$scratch/declined.js" 2> "$scratch/uncaught"; then exit 1; fi
test "$(cat "$scratch/uncaught")" = 'tinyscript: uncaught exception: declined
    at declined.js:1:26'
# Member names with \u escapes are their decoded names: read, called, kept as a method (p1-lower-expressions).
cat > "$scratch/escaped-members.js" <<'SOURCE'
const order = { o: 1, total() { return this.o + 1; }, break: 5 };
const items = new Set([1]);
console.log(order.\u{6F}, order.o, order.\u{74}otal(), order.break, order?.\u{6F}, items.has(1), Math.max(1, 2));
SOURCE
test "$("$binary" run --script "$scratch/escaped-members.js")" = '1 1 2 5 1 true 2'
# ??, && and || over operands of every kind: known null, undefined, objects, arrays, functions,
# a right that throws; ?? beside && unparenthesized is a SyntaxError (p1-lower-expressions).
cat > "$scratch/logical-kinds.js" <<'SOURCE'
function decline() { throw new Error("declined"); }
let pending;
const order = { id: 3 }, items = [5];
let outcome;
try { outcome = pending ?? decline(); } catch (error) { outcome = error.message; }
console.log(null ?? 42, null ?? undefined, null ?? order.id, (null ?? items)[0], 1 && order.id, (1 && items)[0],
    typeof (1 && decline), null && 1, undefined || "draft", outcome, 0 ?? 1, items ?? 0);
SOURCE
test "$("$binary" run --script "$scratch/logical-kinds.js")" = '42 undefined 3 5 3 5 function null draft declined 0 5'
echo 'console.log(0 && 0 ?? true);' > "$scratch/mixed-nullish.js"
if "$binary" run --script "$scratch/mixed-nullish.js" 2> "$scratch/mixed-nullish.err"; then exit 1; fi
grep -q 'needs parentheses' "$scratch/mixed-nullish.err"
# Closures in parameter defaults; a default that names another parameter.
test "$("$binary" run tests/parameter-closures.js)" = 0
# "use strict" beside non-simple parameters is a syntax error; the parameter scope's gaps are refused.
printf '%s\n' 'function f(a = 1) { "use strict"; return a; }' > "$scratch/strict-defaults.js"
if "$binary" run --script "$scratch/strict-defaults.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'strict-defaults.js:1:[0-9]*: syntax error: "use strict" in a function with non-simple parameters' "$scratch/error"
# The parameters' scope: the body's declarations are not visible from it; a body var of a parameter's
# name is a second binding starting with its value.
cat > "$scratch/parameter-scope.js" <<'SOURCE'
let rate = "outer";
function price(read = () => rate) { var rate = 1; return read(); }
function total(amount, read = () => amount, write = (value) => { amount = value; }) {
    var amount;
    const before = amount;
    write(5);
    amount = 7;
    return [before, amount, read()].join();
}
console.log(price(), total(1));
SOURCE
test "$("$binary" run --script "$scratch/parameter-scope.js")" = 'outer 1,7,5'
# ++ and -- through parentheses and assertions; a computed key converted once for a read and a
# write of one reference (o[k]++, o[k] += v, o[k] ||= v), after a null base throws; an update of
# this, a call or eval is a SyntaxError (p1-lower-expressions).
cat > "$scratch/update-targets.js" <<'SOURCE'
let quantity = 1;
(quantity)++;
((quantity))--;
++(quantity);
const cart = { total: 1 }, line = { toString() { conversions++; return "sku"; } };
let conversions = 0;
(cart.total)++;
cart[line]++;
cart[line] += 1;
cart[line] ||= 9;
let declined = "no";
try { const missing = null; missing[line]++; } catch (error) { declined = error.constructor.name; }
console.log(quantity, cart.total, conversions, cart.sku, declined);
SOURCE
test "$("$binary" run --script "$scratch/update-targets.js")" = '2 2 3 9 TypeError'
for target in 'this' 'eval' 'arguments' 'total()' 'cart?.total' '(new.target)'; do
    echo "function f() { $target++; }" > "$scratch/update-invalid.js"
    if "$binary" run --script "$scratch/update-invalid.js" 2> /dev/null; then exit 1; fi
done
# An assignment's target: parentheses looked through; undefined's write throws at run time; a
# literal, a call, an optional chain, this or a parenthesized pattern is a SyntaxError.
cat > "$scratch/assignment-targets.js" <<'SOURCE'
let total = 1, tax = 2;
const order = { total: 1 }, declined = [];
(total) = 5;
((order.total)) = 6;
(order["total"]) += 1;
[total, tax] = [tax, total];
try { undefined = 1; } catch (error) { declined.push(error.name); }
try { undefined++; } catch (error) { declined.push(error.name); }
console.log(total, tax, order.total, declined.join());
SOURCE
test "$("$binary" run --script "$scratch/assignment-targets.js")" = '2 5 7 TypeError,TypeError'
for target in '(1) += 1' 'total() = 2' 'order?.total = 2' 'this = 2' '([total]) = [2]' '[total] += 2'; do
    echo "function f() { $target; }" > "$scratch/assignment-invalid.js"
    if "$binary" run --script "$scratch/assignment-invalid.js" 2> "$scratch/assignment-invalid.err"; then exit 1; fi
    grep -q 'syntax error' "$scratch/assignment-invalid.err"
done
# delete super.name and delete super[key] throw a ReferenceError after evaluating the key, which
# is not converted (p1-lower-expressions).
cat > "$scratch/delete-super.js" <<'SOURCE'
class Ledger { total() { return 1; } }
let evaluated = 0;
class Invoice extends Ledger {
    total() { try { delete super.total; } catch (error) { return error.constructor.name; } }
    void(key) { try { delete super[(evaluated++, key)]; } catch (error) { return error.constructor.name; } }
}
const invoice = new Invoice();
console.log(invoice.total(), invoice.void({ toString() { throw new Error("converted"); } }), evaluated);
SOURCE
test "$("$binary" run --script "$scratch/delete-super.js")" = 'ReferenceError ReferenceError 1'
# super.p = v, super[k] op= v and super.p++ write through the super base with this as the receiver;
# a refused write throws (p1-lower-expressions).
cat > "$scratch/super-writes.js" <<'SOURCE'
class Ledger { get balance() { return 10; } set balance(value) { this.recorded = value; } }
class Account extends Ledger {
    settle() { super.balance = 3; super["balance"] += 5; const before = super.balance++; return [this.recorded, before]; }
    freeze() { Object.freeze(this); try { super.closed = true; } catch (error) { return error.constructor.name; } }
}
const account = new Account();
console.log(account.settle().join(), account.freeze());
SOURCE
test "$("$binary" run --script "$scratch/super-writes.js")" = '11,10 TypeError'
# super.p ||= v, &&= v, ??= v read the base once and evaluate v only when they assign; super[k]
# evaluates k before it reads the base (p1-lower-expressions).
cat > "$scratch/super-logical.js" <<'SOURCE'
class Ledger {}
Object.assign(Ledger.prototype, { discount: 0, total: 1, note: null });
let fees = 0;
const fee = () => (++fees, 7);
const replacement = { mark() { return "replaced"; } };
class Invoice extends Ledger {
    settle() { return [super.discount ||= fee(), super.total ||= fee(), super.total &&= fee(), super.note ??= fee(), fees]; }
    read(key) { return super[key()](); }
}
const invoice = new Invoice();
console.log(invoice.settle().join(), invoice.read(() => { Object.setPrototypeOf(Invoice.prototype, replacement); return "mark"; }));
const prices = new Map([["sku", 3]]);
console.log(prices.get?.("sku"), prices.missing?.("sku"));
SOURCE
test "$("$binary" run --script "$scratch/super-logical.js")" = '7,1,7,7,3 replaced
3 undefined'
# `accessor x` is an auto-accessor field, refused until it is lowered; `accessor` alone is a field's
# name, and a block comment ends at a `*/` after other stars (p1-grammar-census).
printf 'class Order { accessor total = 1; }\n' > "$scratch/auto-accessor.js"
if "$binary" run "$scratch/auto-accessor.js" 2> "$scratch/auto-accessor.err"; then exit 1; fi
grep -q 'accessor class fields are not supported' "$scratch/auto-accessor.err"
printf '/*\n**/\nclass Order { accessor = 2; static accessor; }\nconsole.log(new Order().accessor, Order.accessor);\n' > "$scratch/accessor-name.js"
test "$("$binary" run "$scratch/accessor-name.js")" = '2 undefined'
# An arrow's arguments is its function's object.
test "$("$binary" run tests/arrow-arguments.js)" = 0
# An arrow's super is its method's.
test "$("$binary" run tests/arrow-super.js)" = 0
# An import phase is refused, not imported eagerly; `import defer from` is a default import (p1-grammar-census).
mkdir -p "$scratch/phases"
echo 'export default 7;' > "$scratch/phases/orders.js"
echo 'import defer * as orders from "./orders.js"; console.log(orders.default);' > "$scratch/phases/main.js"
if "$binary" run "$scratch/phases/main.js" 2> "$scratch/phases.err"; then exit 1; fi
grep -q 'import defer and import source are not supported' "$scratch/phases.err"
echo 'import defer from "./orders.js"; console.log(defer);' > "$scratch/phases/main.js"
test "$("$binary" run "$scratch/phases/main.js")" = 7
# Early errors of classes, strict names and delete (p1-lower-functions).
for source in 'class static {}' 'class let {}' 'class yield {}' 'let static = 1;' 'function f(implements) {}' \
    'class C { *constructor() {} }' 'class C { async constructor() {} }' 'class C extends () => {} {}' \
    'class C extends (o => o.#x) { #x; }' 'class C { #m() {} n() { super.#m; } }' 'class C { m() { delete this.#x; } #x; }' \
    'let q = 1; delete q;'; do
    printf '%s\n' "$source" > "$scratch/early.js"
    if "$binary" run --script "$scratch/early.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q '^tinyscript: early.js:[0-9]*:[0-9]*: syntax error: ' "$scratch/error"
done
# An arguments label is no reference; a field's function value has locals of its own; typeof arguments.
cat > "$scratch/field-functions.js" <<'SOURCE'
class Ledger {
    total = (amount) => { const fee = 1; arguments: for (;;) break arguments; return amount + fee; };
    static rate = function (base) { let scaled = base * 2; return scaled; };
}
function kind() { return typeof arguments; }
console.log(new Ledger().total(2), Ledger.rate(3), kind(), (function () { return (() => typeof arguments)(); })());
SOURCE
test "$("$binary" run --script "$scratch/field-functions.js")" = '3 6 object object'
# An arrow's super() is its constructor's.
test "$("$binary" run tests/arrow-super-call.js)" = 0
# super() outside a derived constructor and a private key in an object literal are early errors; a
# parameter its default reads in its dead zone throws when the default runs.
for source in 'const o = { m() { super(); } };' 'class A { constructor() { super(); } }' \
    'class A extends Object { x = super(); }' 'class C { f = { *#m() {} }; }'; do
    printf '%s\n' "$source" > "$scratch/early.js"
    if "$binary" run --script "$scratch/early.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q '^tinyscript: early.js:[0-9]*:[0-9]*: syntax error: ' "$scratch/error"
done
cat > "$scratch/dead-parameters.js" <<'SOURCE'
function charge(amount = fee, fee) { return amount; }
function refund({ total = total }) { return total; }
const kinds = [];
try { charge(undefined, 1); } catch (error) { kinds.push(error.constructor.name); }
try { refund({}); } catch (error) { kinds.push(error.constructor.name); }
console.log(kinds.join(), charge(5, 1), refund({ total: 2 }));
SOURCE
test "$("$binary" run --script "$scratch/dead-parameters.js")" = 'ReferenceError,ReferenceError 5 2'
# Comments anywhere in a class, a method's head, a parameter list, a key or before a function value.
cat > "$scratch/comments.js" <<'SOURCE'
class /* a */ Ledger /* b */ extends /* c */ Object /* d */ { /* e */ constructor /* f */ ( /* g */ ) /* h */ { super(); }
    get /* i */ total /* j */ () { return 3; } static /* k */ kind /* l */ () { return "ledger"; } }
const order = { get /* m */ id() { return 7; }, /* n */ amount: 2, line /* o */ () { return 1; } };
let charge = /* p */ (a /* q */ = /* r */ 1, /* s */ { b /* t */ = 2 } = {}) /* u */ => a + b;
console.log(new Ledger().total, Ledger.kind(), order.id, order.amount, order.line(), charge(), charge.name);
SOURCE
test "$("$binary" run --script "$scratch/comments.js")" = '3 ledger 7 2 1 3 charge'
# A duplicate label and yield outside a generator (a static block's, an arrow's) are early errors.
for source in 'a: a: ;' 'a: { b: { a: ; } }' 'class C { static { yield; } }'; do
    printf '%s\n' "$source" > "$scratch/early.js"
    if "$binary" run --script "$scratch/early.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q '^tinyscript: early.js:[0-9]*:[0-9]*: syntax error: ' "$scratch/error"
done
# The CLI prints a Number as Number::toString does: console.log's, main's result, an uncaught throw.
printf 'const zero = 0;\nconsole.log(zero / zero);\nconsole.log(-0);\nconsole.log(1 / zero);\nconsole.log(0.1);\n' > "$scratch/numbers.js"
test "$("$binary" run --script "$scratch/numbers.js")" = 'NaN
0
Infinity
0.1'
printf 'export function main() { return 0.1; }\n' > "$scratch/number-result.js"
test "$("$binary" run "$scratch/number-result.js")" = 0.1
printf 'throw 0.1;\n' > "$scratch/number-thrown.js"
if "$binary" run --script "$scratch/number-thrown.js" 2> "$scratch/number-thrown.err"; then exit 1; fi
grep -q 'uncaught exception: 0.1$' "$scratch/number-thrown.err"
# A computed key names its function through parentheses and comments; Reflect.construct called.
cat > "$scratch/named-keys.js" <<'SOURCE'
const handlers = { ["refund"]: (/* c */ function () {}), ["charge"]: (/* d */ () => 0), ["void"]: (0, function () {}) };
class Order { constructor(id) { this.id = id; this.kind = new.target.name; } }
class Rush extends Order {}
const made = Reflect.construct(Order, [4], Rush);
console.log(handlers.refund.name, handlers.charge.name, JSON.stringify(handlers.void.name), made.id, made.kind, made instanceof Rush);
SOURCE
test "$("$binary" run --script "$scratch/named-keys.js")" = 'refund charge "" 4 Rush true'
# A closure in a default reads a later parameter through its cell: uninitialized until the list reaches it.
cat > "$scratch/later-parameters.js" <<'SOURCE'
function quote(price = () => tax, tax = 2) { return price(); }
function early(total = (() => fee)(), fee) { return total; }
function rest(first = () => items.length, ...items) { return first(); }
let caught = "none";
try { early(undefined, 1); } catch (error) { caught = error.constructor.name; }
console.log(quote(), quote(undefined, 5), caught, rest(undefined, "a", "b"));
SOURCE
test "$("$binary" run --script "$scratch/later-parameters.js")" = '2 5 ReferenceError 2'
# A binding named undefined shadows the global's (a parameter, a let, a capture); Number(x) after
# the global Number is replaced calls the replacement.
cat > "$scratch/shadowed-globals.js" <<'SOURCE'
function quote(Infinity, NaN, undefined) { return [Infinity, NaN, undefined].join(); }
function counter() { let undefined = 4; undefined++; undefined += 2; return undefined; }
function later(undefined) { return () => undefined; }
function swap(value) { globalThis.Number = (amount) => "replaced " + amount; return value; }
const before = Number(swap("4"));
console.log(quote(1, 3, 13), counter(), later(8)(), typeof undefined, before, Number(4));
SOURCE
test "$("$binary" run --script "$scratch/shadowed-globals.js")" = '1,3,13 7 8 undefined 4 replaced 4'
# super in an arrow outside every method, and super() outside a derived constructor's, are early errors.
for source in 'async () => super.x;' 'function f() { return () => super.x; }' 'async () => super();' \
    'class A { m() { return () => super(); } }'; do
    printf '%s\n' "$source" > "$scratch/early.js"
    if "$binary" run --script "$scratch/early.js" > "$scratch/error" 2>&1; then exit 1; fi
    grep -q '^tinyscript: early.js:[0-9]*:[0-9]*: syntax error: ' "$scratch/error"
done
# A name a function's top-level pattern declares, captured by a closure: a cell the pattern writes.
cat > "$scratch/captured-patterns.js" <<'SOURCE'
function checker(rules) {
    const { limit } = rules;
    let [first, { fee }] = rules.pairs;
    const early = () => late;
    let caught = "none";
    try { early(); } catch (error) { caught = error.constructor.name; }
    const { late } = rules;
    function within(amount, seen = []) { return amount <= limit && seen.length === 0; }
    const total = () => first + fee;
    first = 10;
    return [within(3), total(), caught, early()].join();
}
console.log(checker({ limit: 5, pairs: [1, { fee: 2 }], late: "ok" }));
SOURCE
test "$("$binary" run --script "$scratch/captured-patterns.js")" = 'true,12,ReferenceError,ok'
# ??=, ||= and &&= of a module binding, a captured local and an object value.
cat > "$scratch/logical-names.js" <<'SOURCE'
let prefix;
let made = 0;
function make() { ++made; return "run" + made; }
export function main() {
    const first = (prefix ??= make()), second = (prefix ??= make());
    let failure;
    const seen = () => failure;
    failure ??= { error: "declined" };
    let pending = 0;
    pending ||= { count: 2 };
    console.log(first, second, made, seen().error, pending.count);
}
SOURCE
test "$("$binary" run "$scratch/logical-names.js")" = 'run1 run1 1 declined 2'
# A spread in an optional call: the arguments spread only when the call takes place.
printf '%s\n' 'let built = 0; const args = () => { ++built; return [1, 2]; };' \
    'const order = { lines: [3, 4], total(a, b) { return a + b; } };' \
    'console.log(order.total?.(...order.lines), order.refund?.(...args()), built, order?.total(...args()), built);' > "$scratch/optional-spread.js"
test "$("$binary" run --script "$scratch/optional-spread.js")" = '7 undefined 0 3 1'
# A function expression's body declares its own name again: the declaration shadows the name.
printf '%s\n' 'const toJSON = function toJSON() { const { toJSON, ...rest } = this; return [toJSON, Object.keys(rest).join()].join(); };' \
    'const retry = function retry(n) { if (n) return retry(n - 1) + 1; var count = 0; return count; };' \
    'console.log(toJSON.call({ toJSON: 1, id: 2 }), retry(3));' > "$scratch/own-name.js"
test "$("$binary" run --script "$scratch/own-name.js")" = '1,id 3'
# Math's and Number's calls with spread arguments in a function: the generic call.
printf '%s\n' 'function cheapest(prices) { return Math.min(...prices.map((p) => p[1])) + Number(...["1"]); }' \
    'console.log(cheapest([["a", 3], ["b", 2]]));' > "$scratch/math-spread.js"
test "$("$binary" run --script "$scratch/math-spread.js")" = 3
# A write to a function's const throws a TypeError once its value is made: c = v (a ReferenceError
# in its dead zone), c op= v after reading c, c++; a declaration may take the assignment's value.
cat > "$scratch/const-writes.js" <<'SOURCE'
const out = [];
function attempt(label, f) { try { f(); out.push(label + ":none"); } catch (e) { out.push(label + ":" + e.constructor.name); } }
function plain() { const c = 1; let seen = 0; attempt("set", () => { c = (seen++, 2); }); return seen + "/" + c; }
out.push(plain());
function compound() { const c = 1; attempt("add", () => { c += 2; }); return c; }
out.push(compound());
function update() { const c = 1; attempt("post", () => { c++; }); attempt("pre", () => { --c; }); return c; }
out.push(update());
function direct() { const c = 5; try { c = 6; } catch (e) { return e.constructor.name + c; } }
out.push(direct());
function dead() { try { c = 1; } catch (e) { return e.constructor.name; } const c = 0; }
out.push(dead());
function value() { const c = 1; try { const r = (c = 3); return r; } catch (e) { return e.name; } }
out.push(value());
console.log(out.join(" "));
SOURCE
test "$("$binary" run --script "$scratch/const-writes.js")" = 'set:TypeError 1/1 add:TypeError 1 post:TypeError pre:TypeError 1 TypeError5 ReferenceError TypeError'
# delete f() evaluates the call and is true; a call that throws throws (13.5.1.2).
cat > "$scratch/delete-call.js" <<'SOURCE'
let calls = 0;
function foo() { calls++; return 1; }
function boom() { throw new RangeError("x"); }
const o = { f: foo, p: 1 };
let thrown = "none";
try { delete boom(); } catch (e) { thrown = e.name; }
console.log(delete foo(), delete o.f(), delete o?.f(), delete o.p, "p" in o, calls, thrown, delete null?.f());
SOURCE
test "$("$binary" run --script "$scratch/delete-call.js")" = 'true true true true false 3 RangeError true'
# c ||= v, &&= v, ??= v of a const throw a TypeError only in the arm that assigns, after v.
cat > "$scratch/const-logical.js" <<'SOURCE'
function run() {
    const fixed = 1, none = null, zero = 0, out = [];
    let evaluated = 0;
    const v = () => (++evaluated, 9);
    const attempt = (label, f) => { try { out.push(label + "=" + f()); } catch (e) { out.push(label + ":" + e.name); } };
    attempt("or", () => fixed ||= v());
    attempt("and", () => fixed &&= v());
    attempt("nullish", () => none ??= v());
    attempt("set", () => fixed ??= v());
    attempt("zero", () => zero &&= v());
    fixed ||= v();
    return out.join(" ") + " " + evaluated;
}
console.log(run());
SOURCE
test "$("$binary" run --script "$scratch/const-logical.js")" = 'or=1 and:TypeError nullish:TypeError set=1 zero=0 2'
# A TypeScript default import (import name from) binds the name, read in a function and at the top.
mkdir -p "$scratch/default-import"
printf 'export default true;\n' > "$scratch/default-import/flag.ts"
printf "import isDevelopment from './flag.ts';\nconsole.log(isDevelopment);\nexport function main() { return isDevelopment ? 1 : 2; }\n" > "$scratch/default-import/index.ts"
test "$("$binary" run "$scratch/default-import/index.ts")" = 'true
1'
# return; in a function annotated void returns nothing, through finally too; a value still returns.
cat > "$scratch/void-return.ts" <<'SOURCE'
function log(m: string): void { console.log(m); }
function a(x: number): void { if (x) { return; } console.log("a", x); }
function b(x: number): void { try { if (x) return; console.log("b-try"); } finally { console.log("b-finally"); } }
function c(x: number): void { return log("c" + x); }
function d(x: number): void { return (x as any); }
export function main() { a(1); a(0); b(1); b(0); c(2); console.log(a(1), d(7)); return 0; }
SOURCE
test "$("$binary" run "$scratch/void-return.ts")" = 'a 0
b-finally
b-try
b-finally
c2
undefined 7
0'
# class A implements I: the implements clause is erased, and A is no derived class.
printf 'interface Priced { price(): number }\nclass Order implements Priced { price() { return 1; } }\nclass Base {}\nclass Rush extends Base implements Priced { price() { return 2; } }\nconsole.log(new Order().price(), Object.getPrototypeOf(Order.prototype) === Object.prototype, new Rush() instanceof Base);\n' > "$scratch/implements.ts"
test "$("$binary" run --script "$scratch/implements.ts")" = '1 true true'
# A class expression with an implements clause and no name (TypeScript): no name, no parent.
printf 'interface Priced { price(): number }\nconst Order = class implements Priced { price() { return 4; } };\nconst Rush = class Named implements Priced { price() { return 5; } };\nconsole.log(new Order().price(), new Rush().price(), Object.getPrototypeOf(Order.prototype) === Object.prototype);\n' > "$scratch/class-expression-implements.ts"
test "$("$binary" run --script "$scratch/class-expression-implements.ts")" = '4 5 true'
# An invalid escape in a template that is not tagged is a SyntaxError.
for escape in '\x0' '\u{110000}' '\01' '\u00g0'; do
    printf 'const quote = `%s`;\n' "$escape" > "$scratch/template-escape.js"
    if "$binary" run --script "$scratch/template-escape.js" 2> "$scratch/template-escape.err"; then exit 1; fi
    grep -q 'syntax error: an invalid escape in a template literal' "$scratch/template-escape.err"
done
# A tag's template after an optional chain is a SyntaxError (tests/tagged-template.js has the rest).
printf 'const o = { f() {} };\no?.f`x`;\n' > "$scratch/tagged-optional.js"
if "$binary" run --script "$scratch/tagged-optional.js" 2> "$scratch/tagged-optional.err"; then exit 1; fi
grep -q 'syntax error: a tagged template in an optional chain' "$scratch/tagged-optional.err"
# A chain on super goes on after super(...), super.x or super.x(...) as any value's does; super.x?.()
# calls with this, its arguments evaluated only when the method is there; ?. may have spaces around it.
cat > "$scratch/super-chains.js" <<'JS'
class A { a() { return this.v ?? { c: 3 }; } get g() { return { h: 4 }; } }
let evaluated = 0;
class B extends A {
    constructor() { super(); this.made = typeof super.a?.name; }
    m() { return [super.a?.c, super.a()?.c, super.nope?.x, super["a"]?.name, super.g.h, super.a?.(), super.b?.(++evaluated)]; }
}
const b = new B(), o = { f() { return this.n; }, n: 7, a: { b: 2 } };
console.log(JSON.stringify(b.m()), b.made, evaluated, o ?. f(), o ?. ["n"], o ?. a ?. b);
JS
test "$("$binary" run --script "$scratch/super-chains.js")" = '[null,3,null,"a",4,{"c":3},null] string 0 7 7 2'
# import.meta: one ordinary object per module, with a null prototype, made at its first read and the
# same in every function of the module; another module's is another. Not a target; not in a Script.
mkdir -p "$scratch/meta"
printf 'export const meta = import.meta;\n' > "$scratch/meta/other.js"
cat > "$scratch/meta/index.js" <<'JS'
import { meta } from "./other.js";
const first = import.meta;
function read() { return import.meta; }
export function main() {
    import.meta.order = 7;
    return [first === read(), first === (() => import.meta)(), first !== meta, Object.getPrototypeOf(first) === null,
        Object.isExtensible(first), read().order, Object.keys(meta).length].join(" ");
}
JS
test "$("$binary" run --raw "$scratch/meta/index.js")" = 'true true true true true 7 0'
for source in 'import.meta = 1;' 'import.meta++;' 'for (import.meta of []) ;'; do
    printf 'export function main() { %s }\n' "$source" > "$scratch/meta-target.js"
    if "$binary" run "$scratch/meta-target.js" 2> "$scratch/meta-target.err"; then exit 1; fi
    grep -q 'syntax error: invalid assignment target' "$scratch/meta-target.err"
done
printf 'import.meta;\n' > "$scratch/meta-script.js"
if "$binary" run --script "$scratch/meta-script.js" 2> "$scratch/meta-script.err"; then exit 1; fi
grep -q 'syntax error: import.meta outside a module' "$scratch/meta-script.err"
# Two parameters of one function with the same name, either inside a pattern, are an early error.
for source in '(x, [x]) => 1;' '({y: x, x}) => 1;' '([x], ...x) => 1;' 'function f(a, {b: [a]}) {}'; do
    printf '%s\n' "$source" > "$scratch/pattern-parameters.js"
    if "$binary" run --script "$scratch/pattern-parameters.js" 2> "$scratch/pattern-parameters.err"; then exit 1; fi
    grep -q 'syntax error: duplicate parameter' "$scratch/pattern-parameters.err"
done
printf '%s\n' 'const f = ({a: x}, [y], z = (x) => x) => [x, y, z(3)].join();' 'console.log(f({a: 1}, [2]));' > "$scratch/pattern-parameters.js"
test "$("$binary" run --script "$scratch/pattern-parameters.js")" = '1,2,3'
# Early errors the grammar takes: an empty argument, an in in a for statement's initializer outside
# the forms that allow it, a private name on in's right side. The allowed forms still run.
for source in 'f(1,,2);' 'for (true ? 0 : 0 in {}; false;) ;' "for ('' in {} ? 0 : 0; false;) ;" 'for (x => x in {};;) break;' \
    'class C { #f; m() { return #f in #f in this; } }'; do
    printf 'function f() {}\n%s\n' "$source" > "$scratch/no-in.js"
    if "$binary" run --script "$scratch/no-in.js" 2> "$scratch/no-in.err"; then exit 1; fi
    grep -q 'syntax error: ' "$scratch/no-in.err"
done
printf '%s\n' 'function f(x) { return x; }' 'for (var a = [1 in {}], b = f(2 in {}), c = true ? 3 in {} : 0, d = `${4 in {}}`, e = (5 in {}); false;) ;' \
    'class C { #f; static has(o) { return #f in o in { true: 1 }; } }' 'console.log(f(1, 2,), C.has(new C), a[0], b, c, d, e);' > "$scratch/in-allowed.js"
test "$("$binary" run --script "$scratch/in-allowed.js")" = '1 true false false false false false'
