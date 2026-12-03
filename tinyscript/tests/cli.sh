#!/bin/sh
set -eu
binary=$1
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

test "$("$binary" run examples/cli -- hello world)" = 'hello world'
"$binary" compile -g --entrypoint index.ts --out "$scratch/build/" examples/cli
test "$("$binary" run "$scratch/build/index.wasm" -- hello world)" = 'hello world'
"$binary" disassemble "$scratch/build/index.wasm" > "$scratch/assembly"
grep -q 'func 6 main' "$scratch/assembly"
grep -q 'call 2' "$scratch/assembly"
test "$("$binary" run examples/retry)" = 16
test "$("$binary" run examples/retry/index.js)" = 16
printf '%s\n' 'export function main(): number { return 12 / 3; }' > "$scratch/typed.ts"
test "$("$binary" run "$scratch/typed.ts")" = 4
cp "$scratch/typed.ts" "$scratch/wrong-dialect.js"
if "$binary" run "$scratch/wrong-dialect.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'invalid source' "$scratch/error"
printf '%s\n' 'export function main() { return 1.5 * (3 + 2); }' > "$scratch/number.js"
test "$("$binary" run "$scratch/number.js")" = 7.5
printf '%s\n' 'export function main() { const n = 1; n = 2; return n; }' > "$scratch/invalid.js"
if "$binary" run "$scratch/invalid.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'cannot assign to const' "$scratch/error"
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
grep -q 'policy/retry.ts:1:22: could not resolve imported source' "$scratch/error"
printf '%s\n' 'export function main() { if (false) { return 12; } }' > "$scratch/bad-return.js"
if "$binary" run "$scratch/bad-return.js" > "$scratch/error" 2>&1; then exit 1; fi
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
