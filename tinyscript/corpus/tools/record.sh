#!/bin/sh
# Record corpus transcripts on QuickJS-ng.
#
#   corpus/tools/record.sh RECORDER [NAME...]
#
# Run from the tinyscript directory; RECORDER is record-quickjs, built from
# corpus/tools/record-quickjs.c (corpus/run.sh builds it). For each program
# of corpus/selection.xml (or each NAME): draft.xq makes its draft (keeping
# the canned replies of its transcript, if one exists), compile.xq compiles
# it, the recorder runs it and record.xq writes corpus/transcripts/NAME.xml.
# A program that does not end with exit 0 is reported, its transcript
# written anyway, so the reason can be read in it and in $OUT/NAME.json.
set -u
recorder=$1
shift
sxml=${SXML:-sxml}
out=${OUT:-build/corpus/record}
mkdir -p "$out"
if [ $# -eq 0 ]; then
    set -- $("$sxml" xquery --method=text \
        --expression='declare default element namespace "urn:tinyscript:corpus"; string-join(//program/@name, " ")' \
        --context-item=corpus/selection.xml)
fi
status=0
for name in "$@"; do
    draft=corpus/transcripts/.draft-$name.xml
    if ! "$sxml" xquery --allow-file-access --param=name="$name" --param=output="$draft" \
            corpus/tools/draft.xq >/dev/null 2>"$out/$name.err"; then
        echo "DRAFT $name: $(tail -n 3 "$out/$name.err")"
        status=1
        continue
    fi
    if ! "$sxml" xquery --allow-file-access --param=transcript="$draft" --param=output="$out/$name.cbor" \
            ${COMPILE:-tests/transcripts/compile.xq} >/dev/null 2>"$out/$name.err"; then
        echo "COMPILE $name: $(tail -n 3 "$out/$name.err")"
        status=1
        continue
    fi
    timeout 60 "$recorder" "$out/$name.cbor" >"$out/$name.json" 2>"$out/$name.err"
    if ! "$sxml" xquery --allow-file-access --param=draft="$draft" --param=recording="$out/$name.json" \
            --param=output=corpus/transcripts/"$name".xml corpus/tools/record.xq >/dev/null 2>>"$out/$name.err"; then
        echo "RECORD $name: $(tail -n 3 "$out/$name.err")"
        status=1
        continue
    fi
    mv "$draft" "$out/$name.draft.xml"
    exit_code=$("$sxml" xquery --method=text --expression="declare variable \$f external; string(json-doc(\$f)?exit)" \
        --param=f="$out/$name.json" 2>/dev/null)
    if [ "$exit_code" = 0 ]; then echo "ok   $name"
    else echo "EXIT $name: $("$sxml" xquery --method=text --expression='declare variable $f external; string(json-doc($f)?uncaught)' --param=f="$out/$name.json" 2>/dev/null | head -c 300)"; status=1
    fi
done
exit $status
