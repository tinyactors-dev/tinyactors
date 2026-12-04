#!/bin/sh
# Replay transcripts on Tinyscript and on QuickJS-ng.
#
#   tests/transcripts/run.sh DRIVER QUICKJS-DRIVER [TRANSCRIPT...]
#
# Run from the tinyscript directory. Each transcript is validated and
# compiled to replay data by compile.xq ($SXML names sxml; the data goes to
# $OUT, build/transcripts by default), then replayed by both drivers. With
# no TRANSCRIPT, every tests/transcripts/*.xml and failing/*.xml runs.
# A transcript under failing/ must fail on both engines, and what the
# driver prints must be failing/NAME.stderr exactly: it tests the drivers.
set -u
driver=$1
quickjs=$2
shift 2
sxml=${SXML:-sxml}
out=${OUT:-build/transcripts}
mkdir -p "$out"
if [ $# -eq 0 ]; then
    set -- tests/transcripts/*.xml tests/transcripts/failing/*.xml
fi
failed=0
for transcript in "$@"; do
    name=$(basename "$transcript" .xml)
    data=$out/$name.cbor
    if ! "$sxml" xquery --allow-file-access --param=transcript="$transcript" --param=output="$data" \
            tests/transcripts/compile.xq >/dev/null; then
        echo "FAIL $name: the transcript does not compile"
        failed=1
        continue
    fi
    case $transcript in
    */failing/*)
        expected=${transcript%.xml}.stderr
        result=ok
        for engine in "$driver" "$quickjs"; do
            if "$engine" "$data" >"$out/$name.stdout" 2>"$out/$name.stderr"; then
                echo "FAIL $name: $(basename "$engine") passed a transcript that must fail"
                result=FAIL
                failed=1
            elif ! cmp -s "$expected" "$out/$name.stderr"; then
                echo "FAIL $name: $(basename "$engine") reported something else:"
                diff "$expected" "$out/$name.stderr" | sed 's/^/    /'
                result=FAIL
                failed=1
            fi
        done
        [ "$result" = ok ] && echo "ok   $name (fails as expected on both engines)"
        ;;
    *)
        result=ok
        for engine in "$driver" "$quickjs"; do
            if ! "$engine" "$data"; then
                echo "FAIL $name on $(basename "$engine")"
                result=FAIL
                failed=1
            fi
        done
        [ "$result" = ok ] && echo "ok   $name (Tinyscript and QuickJS-ng)"
        ;;
    esac
done
exit $failed
