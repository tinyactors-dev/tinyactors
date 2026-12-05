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

