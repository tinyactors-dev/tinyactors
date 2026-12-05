#!/bin/sh
# Bytes per SCXML session, Tinyscript's adapter against core's QuickJS
# datamodel (docs/memory.md). Run from tinyscript/:
#
#   bench/memory/run.sh [COUNT ...]        default: 10000 100000
#
# It builds libtinyscript.a with the Makefile into $BUILD (build/memory),
# links bench/memory/sessions.c against it and core's release libraries
# ($CORE_LIB, default ../tinyactors-core/build/release/lib: build them with
# `mise run build --release` in tinyactors-core, in a checkout of your own),
# and runs every chart on both engines at every count, each in a process of
# its own, one after another. Each run prints its table; the CSV rows go to
# $BUILD/memory.csv.
set -eu
BUILD=${BUILD:-build/memory}
MISE_INSTALLS=${MISE_INSTALLS:-/root/.local/share/mise/installs}
CC=${CC:-$MISE_INSTALLS/clang/22/.mise-bins/clang}
AR=${AR:-$(ls "$MISE_INSTALLS"/conda-llvm-tools/*/bin/llvm-ar | head -n 1)}
SXML=${SXML:-sxml}
CORE=${CORE:-../tinyactors-core}
CORE_LIB=${CORE_LIB:-$CORE/build/release/lib}
QUICKJS=$CORE/third_party/quickjs-ng
COUNTS=${*:-10000 100000}

make -j2 BUILD="$BUILD" CC="$CC" AR="$AR" SXML="$SXML" "$BUILD/libtinyscript.a" "$BUILD/scxml-dom.inc"

WARN="-std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -Wpedantic"
FLAGS="-O2 -g"
"$CC" $FLAGS $WARN -Iinclude -Isrc -I"$BUILD" -I../tinyparse/include -c bench/memory/probe.c -o "$BUILD/memory-probe.o"
"$CC" $FLAGS -std=c11 -Wall -Wextra -Werror -c bench/memory/count.c -o "$BUILD/memory-count.o"
"$CC" $FLAGS $WARN -Iinclude -I"$BUILD" -I"$CORE/include" -I"$CORE/src" -I"$CORE/tests/support" \
    -isystem "$QUICKJS" -c bench/memory/sessions.c -o "$BUILD/memory-sessions.o"
"$CC" $FLAGS $WARN -Iinclude -I"$BUILD" -I"$CORE/include" -I"$CORE/src" \
    -c tests/scxml-datamodel.c -o "$BUILD/memory-adapter.o"
"$CC" $FLAGS "$BUILD/memory-sessions.o" "$BUILD/memory-adapter.o" "$BUILD/memory-probe.o" "$BUILD/memory-count.o" \
    "$CORE/src/basic_http/basic_http.c" -I"$CORE/include" "$BUILD/libtinyscript.a" \
    -L"$CORE_LIB" -ltinyactors_system -ltinyactors_datamodel_ecmascript -ltinyactors_quickjs \
    -ltinyactors_core -ltinyactors_compile -ltinyactors_image -ltinyactors_trace -ltinyactors_base \
    -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free \
    -Wl,--wrap=ta_tinyscript_call,--wrap=ta_tinyscript_run,--wrap=ta_tinyscript_bind_global \
    -Wl,--wrap=ta_tinyscript_write_slot,--wrap=ta_tinyscript_write_cbor_slot -lm -pthread -o "$BUILD/memory-sessions"

CSV=$BUILD/memory.csv
echo "engine,chart,count,region,resident_idle,resident_event,malloc_idle,malloc_event,engine_idle,engine_event,create,init_data,bind_event,evaluate,functions,declarations,workspace_reserved,collected,resident_collected,sessions,ended" > "$CSV"

# chart | event | arguments
CHARTS='counter|message|
policy|tick|--field tick=1
user|connect|--processor chat:client
job|result|--processor urn:jobs:clock --processor urn:jobs:report --processor urn:jobs:run'

for count in $COUNTS; do
    while IFS='|' read -r chart event arguments; do
        for engine in quickjs tinyscript; do
            # shellcheck disable=SC2086 # arguments are words
            "./$BUILD/memory-sessions" --engine "$engine" --chart "bench/memory/charts/$chart.scxml" \
                --count "$count" --event "$event" $arguments > "$BUILD/memory-run.txt"
            grep -v '^csv,' "$BUILD/memory-run.txt"
            grep '^csv,' "$BUILD/memory-run.txt" | cut -d, -f2- >> "$CSV"
        done
    done <<EOF
$CHARTS
EOF
done
echo "CSV: $CSV"
