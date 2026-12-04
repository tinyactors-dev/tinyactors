#!/bin/sh
# Build both replay drivers into BUILD (default build): BUILD/replay, against
# BUILD/libtinyscript.a (make BUILD=... all first), and BUILD/replay-quickjs,
# against the vendored QuickJS-ng. CC names the compiler (the pinned clang).
# The Makefile target this stands in for is in the packet's report.
set -eu
build=${1:-build}
cc=${CC:-clang}
quickjs=../tinyactors-core/third_party/quickjs-ng
warn="-std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -Wpedantic"
mkdir -p "$build/quickjs"
"$cc" -O2 -g $warn -Iinclude -Itests tests/replay.c tests/transcripts/replay-data.c \
    "$build/libtinyscript.a" -lm -o "$build/replay"
for object in quickjs dtoa libregexp libunicode; do
    [ "$build/quickjs/$object.o" -nt "$quickjs/$object.c" ] ||
        "$cc" -O2 -g -std=c11 -D_GNU_SOURCE -I"$quickjs" -c "$quickjs/$object.c" -o "$build/quickjs/$object.o"
done
"$cc" -O2 -g -std=c11 -Wall -Wextra -Werror -I"$quickjs" -Itests tests/replay-quickjs.c \
    tests/transcripts/replay-data.c "$build"/quickjs/*.o -lm -pthread -o "$build/replay-quickjs"
