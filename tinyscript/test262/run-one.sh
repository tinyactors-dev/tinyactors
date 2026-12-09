#!/bin/sh
# Run test262 tests with Tinyscript in strict mode, one after another, and
# print one result line per test:
#   path <TAB> outcome <TAB> reason <TAB> features <TAB> detail
# outcome is pass, fail or skip; reason is empty for a pass, else one of
# compile-error, unsupported, unreadable-import, runtime-error, timeout, wrong-output (a
# failure), or for a skip the reason of the skip table's entry that selects it
# (test262/skips.xml: out-of-scope:<name>, planned:<packet> or stage-3:<feature>), with the
# entry's explanation as the detail. A test with the module flag runs as a module, any other as
# a Script (d-test262-scripts). Paths are relative to test262's test/ directory.
#
# run.sh calls it with the environment below; it is not meant to be run alone.
#   TINYSCRIPT      the tinyscript binary
#   TEST262         the test262 checkout
#   TEST262_SCRATCH a directory where each call makes a directory of its own
#   TEST262_TIMEOUT seconds per test (compile and run together)
#   TEST262_SKIPS   the skip table as skips.xq writes it; without it, each call
#                   reads skips.xml with sxml ($SXML, default sxml)
set -u
here=$(cd "$(dirname "$0")" && pwd)
harness=$TEST262/harness
timeout=${TEST262_TIMEOUT:-10}
mkdir -p "$TEST262_SCRATCH"
work=$(mktemp -d "$TEST262_SCRATCH/worker.XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT HUP INT TERM
tab=$(printf '\t')
skips=${TEST262_SKIPS:-}
if test -z "$skips"; then
    skips=$work/skips.tsv
    "${SXML:-sxml}" xquery --context-item="$here/skips.xml" "$here/skips.xq" > "$skips" ||
        { echo "run-one.sh: could not read $here/skips.xml" >&2; exit 2; }
fi
# Keep a runaway test from taking the machine's memory (kilobytes), and have Tinyscript refuse
# with LIMIT below that (its heap and its run-time compiles together), so the same test gets the
# same budget on every machine.
ulimit -v 4194304 2>/dev/null || true
memory=3G

# Append a file to the program and record the line its segment starts on.
append() {
    printf '%s %s\n' "$((lines + 1))" "$2" >> "$work/segments"
    cat "$1" >> "$program"
    printf '\n' >> "$program"
    lines=$(wc -l < "$program")
}

for test in "$@"; do
    source=$TEST262/test/$test
    # A test may end its lines with CR alone (line-terminator-normalisation-CR.js): awk reads lines.
    eval "$(tr '\r' '\n' < "$source" | awk -f "$here/frontmatter.awk")"
    featurelist=$(printf '%s' "$features" | tr ' ' ',')
    # The first entry of the skip table that selects the test (skips.xml).
    skip=; why=
    while IFS=$tab read -r kind name cause text; do
        case $kind in
            path)
                case $test in "$name"|"$name"/*) skip=$cause; why=$text; break ;; esac
                continue ;;
            flag) names=" $flags " ;;
            feature) names=" $features " ;;
            include) names=" $includes " ;;
            *) continue ;;
        esac
        case $names in *" $name "*) skip=$cause; why=$text; break ;; esac
    done < "$skips"
    if test -n "$skip"; then
        printf '%s\tskip\t%s\t%s\t%s\n' "$test" "$skip" "$featurelist" "$why"
        continue
    fi
    # INTERPRETING.md: a CanBlockIsFalse test runs on a main agent that cannot suspend.
    module=no; async=no; block=
    for flag in $flags; do
        case $flag in
            module) module=yes ;;
            async) async=yes ;;
            CanBlockIsFalse) block=--cannot-block ;;
        esac
    done

    # A fresh directory per test: a module test finds its fixtures beside it.
    rm -rf "$work/case"
    mkdir "$work/case"
    name=$(basename "$test")
    program=$work/case/$name
    : > "$program"
    : > "$work/segments"
    lines=0
    # A module, or a script's import(), finds its fixtures beside it; a computed import() names
    # them as candidates (the compiler reads them only for one).
    candidates=
    for fixture in "$(dirname "$source")"/*_FIXTURE*; do
        test -f "$fixture" && ln -s "$fixture" "$work/case/" && candidates=.
    done
    # A fixture may import another test of its directory by name (instn-iee-err-circular).
    if test -n "$candidates"; then
        for named in $(grep -ho "['\"]\./[^'\"/]*\.js['\"]" "$work"/case/*_FIXTURE* 2>/dev/null | tr -d "'\"" | sort -u); do
            other=$(dirname "$source")/${named#./}
            test -f "$other" && ! test -e "$work/case/${named#./}" && ln -s "$other" "$work/case/"
        done
    fi
    if test "$module" != yes; then
        # INTERPRETING.md: a strict run starts the test with the directive.
        printf '"use strict";\n' > "$program"
        lines=1
    fi
    # INTERPRETING.md: the host defines print.
    printf 'function print(message) { console.log(message); }\n' > "$work/print.js"
    append "$work/print.js" host:print
    # A module test that names $262 gets host-262.js's too, imported, with the host's
    # %AbstractModuleSource% (tinyscript:module-source), which source phase imports' tests read.
    if test "$module" = yes && grep -q '\$262' "$source"; then
        cp "$here/host-262.js" "$work/case/host-262.js"
        printf 'import { host262 as $host262 } from "./host-262.js";\nimport { AbstractModuleSource as $abstractModuleSource } from "tinyscript:module-source";\n$host262().AbstractModuleSource = $abstractModuleSource;\n' > "$work/host.js"
        append "$work/host.js" host:262
    fi
    append "$harness/assert.js" assert.js
    append "$harness/sta.js" sta.js
    # The CLI names an uncaught exception by its name property, which sta.js's Test262Error
    # lacks: a negative runtime test that expects one gives its prototype the name, so that
    # the classification below tells it from an Error or a thrown object (d-strict-harness).
    if test "$negative_phase" = runtime && test "$negative_type" = Test262Error; then
        printf 'Test262Error.prototype.name = "Test262Error";\n' > "$work/name.js"
        append "$work/name.js" host:name
    fi
    test "$async" = yes && append "$harness/doneprintHandle.js" doneprintHandle.js
    # A module's function declarations are the module's, not the global object's: asyncHelpers.js
    # finds $DONE on globalThis, as a Script's declaration would put it.
    if test "$async" = yes && test "$module" = yes; then
        printf 'globalThis.$DONE = $DONE;\n' > "$work/done.js"
        append "$work/done.js" host:done
    fi
    for include in $includes; do
        append "$harness/$include" "$include"
    done
    append "$source" test

    # intl402's tests, and any other that uses Intl, get a host's locale and time zone data, as an
    # embedder supplies it over intl.localeData and intl.timeZone (tools/intl-test262-data.mjs writes
    # the pack); every other test runs with none, on the built-in "en".
    data=
    case $test in intl402/*) data=$here ;; *) grep -q 'Intl\.' "$source" && data=$here ;; esac
    # INTERPRETING.md: the host's $262, for a Script: host-262.js's host262 makes it before the
    # test runs (tinyscript run --global).
    if test "$module" = yes; then
        (cd "$work/case" && timeout -k 2 "$timeout" "$TINYSCRIPT" run --max-memory "$memory" $block ${candidates:+--import-candidates "$candidates"} ${data:+--locale-data "$data/intl-data" --time-zone-data "$data/intl-zones"} "$name" \
            > "$work/stdout" 2> "$work/stderr")
    else
        cp "$here/host-262.js" "$work/case/host-262.js"
        # A Script test that names AbstractModuleSource gets the host's %AbstractModuleSource% on $262.
        host=host-262.js#host262
        if grep -q AbstractModuleSource "$source"; then
            printf 'import { host262 } from "./host-262.js";\nimport { AbstractModuleSource } from "tinyscript:module-source";\nexport function sourced() { const made = host262(); made.AbstractModuleSource = AbstractModuleSource; return made; }\n' > "$work/case/host-source.js"
            host=host-source.js#sourced
        fi
        (cd "$work/case" && timeout -k 2 "$timeout" "$TINYSCRIPT" run --max-memory "$memory" $block ${candidates:+--import-candidates "$candidates"} ${data:+--locale-data "$data/intl-data" --time-zone-data "$data/intl-zones"} \
            --script --global "\$host262=$host" "$name" > "$work/stdout" 2> "$work/stderr")
    fi
    status=$?

    # Classify. The CLI reports a compile error as "name:line:column: kind: message": an
    # early error ECMA-262 defines is a "syntax error", a construct outside the profile
    # "outside the supported profile" (unsupported), and only the first is the compile
    # error a negative test expects (d-list-honest). An import the CLI could not read is
    # neither. An operation the executor refuses at run time ("unsupported runtime
    # operation") is unsupported too, never the runtime error a negative test expects
    # (d-strict-harness).
    kind=
    if test "$status" -eq 124 || test "$status" -eq 137; then
        kind=timeout
    elif test "$status" -ne 0; then
        if grep -q -E "^tinyscript: ([^ ]*:[0-9]+:[0-9]+: syntax error: |could not read source)" "$work/stderr"; then
            kind=compile-error
        elif grep -q -E "^tinyscript: [^ ]*:[0-9]+:[0-9]+: could not read imported source " "$work/stderr"; then
            kind=unreadable-import
        elif grep -q -E "^tinyscript: ([^ ]*:[0-9]+:[0-9]+: |could not compile|unsupported runtime operation)" "$work/stderr"; then
            kind=unsupported
        elif grep -q 'instruction budget exhausted' "$work/stderr"; then
            kind=timeout
        else
            kind=runtime-error
        fi
    fi
    detail=$(awk -v status="$status" -v segments="$work/segments" -v program="$name" '
        BEGIN {
            while ((getline entry < segments) > 0) {
                split(entry, part, " "); count++; start[count] = part[1]; label[count] = part[2]
            }
        }
        NR == 1 {
            text = $0
            sub(/^tinyscript: /, "", text)
            if (match(text, /^[^ ]*:[0-9]+:[0-9]+: /)) {
                location = substr(text, 1, RLENGTH - 2)
                message = substr(text, RLENGTH + 1)
                n = split(location, piece, ":")
                line = piece[n - 1] + 0
                where = "prelude"
                if (substr(location, 1, length(program) + 1) != program ":") count = 0
                for (i = 1; i <= count; i++) if (start[i] <= line) { where = label[i]; offset = start[i] }
                if (count == 0) { where = piece[1]; offset = 1 }
                text = where ":" (line - offset + 1) ": " message
            }
            gsub(/\t/, " ", text)
            print text
            exit
        }
        END { if (NR == 0 && status > 128 && status != 137) print "signal " (status - 128) }
    ' "$work/stderr")

    # A negative test passes only with the error of its phase and of its type: a compile error
    # is a SyntaxError (the CLI's "syntax error"), and a runtime error is an uncaught exception
    # whose name is the type, as the CLI prints it ("uncaught exception: TypeError: ...", or
    # "... in main's promise: ..." for a module's rejected evaluation).
    outcome=pass; reason=
    if test -n "$negative_phase"; then
        case $negative_phase in
            parse|early|resolution) expected=compile-error ;;
            *) expected=runtime-error ;;
        esac
        if test "$kind" != "$expected"; then
            outcome=fail
            if test -n "$kind"; then reason=$kind
            else reason=wrong-output; detail="expected a $negative_phase $negative_type"; fi
        elif test "$expected" = compile-error && test "$negative_type" != SyntaxError; then
            outcome=fail; reason=wrong-output
            detail="expected a $negative_phase $negative_type, not a SyntaxError: $detail"
        elif test "$expected" = runtime-error &&
            ! grep -q -E "^tinyscript: uncaught exception( in main's promise)?: $negative_type(: |\$)" "$work/stderr"; then
            outcome=fail; reason=wrong-output
            detail="expected a $negative_phase $negative_type: $detail"
        fi
    elif test -n "$kind"; then
        outcome=fail; reason=$kind
    elif test "$async" = yes; then
        if ! grep -q '^Test262:AsyncTestComplete' "$work/stdout"; then
            outcome=fail; reason=wrong-output
            detail=$(grep -m1 '^Test262:AsyncTestFailure' "$work/stdout" | tr '\t' ' ')
            test -n "$detail" || detail="no Test262:AsyncTestComplete"
        fi
    fi
    printf '%s\t%s\t%s\t%s\t%s\n' "$test" "$outcome" "$reason" "$featurelist" "$detail"
done
