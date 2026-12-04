#!/bin/sh
# Replay the corpus's transcripts on QuickJS-ng, and count how many pass on
# Tinyscript too (packet p0-corpus-upstream, the command; g-corpus's
# baseline).
#
#   corpus/run.sh [TRANSCRIPT...]
#
# Run from the tinyscript directory. $BUILD (default build/corpus) holds the
# replay drivers the Makefile builds (make BUILD=$BUILD transcripts, or
# $BUILD/replay and $BUILD/replay-quickjs); $SXML names sxml. Each
# transcript of corpus/transcripts/ and corpus/shims/ (or each TRANSCRIPT) is compiled to
# replay data with $COMPILE (default tests/transcripts/compile.xq, which erases
# the TypeScript the corpus's programs use; see its header) into
# $BUILD/corpus-replay, then replayed on QuickJS-ng, which must pass every
# one, and on Tinyscript, which is counted and never fails the run. The
# Tinyscript results are written to $BUILD/corpus-replay/tinyscript.tsv
# (program, ok or the first line its driver printed) and summarized by
# cause: the driver's first line, with the module, line and column taken
# out. Exit status: 0 when QuickJS-ng ran every program to its transcript.
set -u
sxml=${SXML:-sxml}
build=${BUILD:-build/corpus}
compile=${COMPILE:-tests/transcripts/compile.xq}
out=$build/corpus-replay
replay=$build/replay
quickjs=$build/replay-quickjs
for driver in "$replay" "$quickjs"; do
    [ -x "$driver" ] || { echo "corpus/run.sh: no $driver; build it with make BUILD=$build $driver" >&2; exit 2; }
done
mkdir -p "$out"
[ $# -eq 0 ] && set -- corpus/transcripts/*.xml corpus/shims/*.xml
: >"$out/tinyscript.tsv"
total=0
quickjs_passed=0
tinyscript_passed=0
for transcript in "$@"; do
    name=$(basename "$transcript" .xml)
    total=$((total + 1))
    data=$out/$name.cbor
    if ! "$sxml" xquery --allow-file-access --param=transcript="$transcript" --param=output="$data" \
            "$compile" >/dev/null 2>"$out/$name.compile"; then
        echo "FAIL $name: the transcript does not compile: $(tail -n 1 "$out/$name.compile")"
        printf '%s\t%s\n' "$name" "the transcript does not compile" >>"$out/tinyscript.tsv"
        continue
    fi
    if "$quickjs" "$data" >"$out/$name.quickjs" 2>&1; then
        quickjs_passed=$((quickjs_passed + 1))
    else
        echo "FAIL $name on QuickJS-ng:"
        sed 's/^/    /' "$out/$name.quickjs" | head -n 20
    fi
    if "$replay" "$data" >"$out/$name.tinyscript" 2>&1; then
        tinyscript_passed=$((tinyscript_passed + 1))
        printf '%s\tok\n' "$name" >>"$out/tinyscript.tsv"
    else
        printf '%s\t%s\n' "$name" "$(head -n 1 "$out/$name.tinyscript")" >>"$out/tinyscript.tsv"
    fi
done
echo "QuickJS-ng: $quickjs_passed of $total corpus programs ran to their transcripts"
echo "Tinyscript: $tinyscript_passed of $total (the baseline of g-corpus)"
if [ "$tinyscript_passed" -lt "$total" ]; then
    echo "Tinyscript failures by cause:"
    grep -v '	ok$' "$out/tinyscript.tsv" | cut -f2 |
        sed -E 's/^compile: [^ ]*:[0-9]+:[0-9]+: /compile: /; s/ \((corpus|tests)\/[^)]*\)$//; s/^[^:]*: (stdout differs)/\1/' |
        sort | uniq -c | sort -rn | sed 's/^/  /'
fi
[ "$quickjs_passed" -eq "$total" ]
