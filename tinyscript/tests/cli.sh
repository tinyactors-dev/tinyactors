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
