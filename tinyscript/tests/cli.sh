#!/bin/sh
set -eu
binary=$1
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

test "$("$binary" run examples/cli -- hello world)" = 'hello world'
"$binary" compile -g --entrypoint index.ts --out "$scratch/build/" examples/cli
test "$("$binary" run "$scratch/build/index.wasm" -- hello world)" = 'hello world'
"$binary" disassemble "$scratch/build/index.wasm" > "$scratch/assembly"
grep -q 'func 3 main' "$scratch/assembly"
grep -q 'call 2' "$scratch/assembly"
test "$("$binary" run examples/retry)" = 16
printf '%s\n' 'export function main() { return 1.5 * (3 + 2); }' > "$scratch/number.js"
test "$("$binary" run "$scratch/number.js")" = 7.5
printf '%s\n' 'export function main() { const n = 1; n = 2; return n; }' > "$scratch/invalid.js"
if "$binary" run "$scratch/invalid.js" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'cannot assign to const' "$scratch/error"
printf '%s' '\000asm\001\000' > "$scratch/invalid.wasm"
if "$binary" run "$scratch/invalid.wasm" > "$scratch/error" 2>&1; then exit 1; fi
grep -q 'invalid or unsupported WebAssembly image' "$scratch/error"
"$binary" help | grep -q '^Usage:'
