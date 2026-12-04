#!/bin/sh
set -eu
binary=$1
output=$2
shift 2
tool=${VALGRIND:-valgrind}
mkdir -p "$output"
for sample in "$@"; do
    name=${sample##*/}
    name=${name%.js}
    for engine in tinyscript quickjs; do
        # The additional options are deliberately split into individual arguments.
        # shellcheck disable=SC2086
        "$tool" ${VALGRIND_OPTIONS:-} --tool=callgrind --collect-atstart=no \
            --toggle-collect="run_$engine" --callgrind-out-file="$output/$name-$engine.callgrind" \
            --log-file="$output/$name-$engine.log" \
            "$binary" "$sample" "$engine" > "$output/$name-$engine.result"
    done
    cmp "$output/$name-tinyscript.result" "$output/$name-quickjs.result"
    tinyscript=$(awk '/^summary:/ {print $2}' "$output/$name-tinyscript.callgrind")
    quickjs=$(awk '/^summary:/ {print $2}' "$output/$name-quickjs.callgrind")
    test "$tinyscript" -gt 0
    test "$quickjs" -gt 0
    awk -v peer="${TA_BENCH_PEER:-QuickJS-ng}" -v name="$name" -v tinyscript="$tinyscript" -v quickjs="$quickjs" \
        'BEGIN { printf "%s: Tinyscript %.0f, %s %.0f instructions (%.2fx %s/Tinyscript)\n", name, tinyscript, peer, quickjs, quickjs/tinyscript, peer }'
done
