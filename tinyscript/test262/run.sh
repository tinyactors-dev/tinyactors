#!/bin/sh
# Run test262 in strict mode with Tinyscript and compare the failures with
# expected-failures.txt.
#
#   test262/run.sh [options] [path-or-glob...]
#
# Paths are relative to test262's test/ directory (built-ins/Array,
# 'language/statements/class/*.js'); with none, every directory, staging included.
# Options:
#   --build DIR    Tinyscript's build directory (default build/t262, or $BUILD);
#                  results go to DIR/test262/
#   --jobs N       parallel processes (default 2)
#   --timeout S    seconds per test (default 10)
#   --update       rewrite expected-failures.txt with this run's failures
#                  (for the tests this run covers; other entries are kept, and
#                  the tests skips.xml skips leave it)
#
# TEST262 names the test262 checkout (default build/test262), fetched there at
# the pinned commit when it is not. The tests skips.xml selects are not run: each
# is reported with its reason (out-of-scope:<name>, planned:<packet>,
# stage-3:<feature>),
# read with sxml ($SXML, default sxml).
#
# Exits nonzero when a test fails that the list does not name, a test the list
# names passes, or a test the list names is skipped: the list only shrinks, and
# changes with the fix.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
build=${BUILD:-build/t262}
jobs=2
timeout=10
update=no
while test $# -gt 0; do
    case $1 in
        --build) build=$2; shift 2 ;;
        --jobs) jobs=$2; shift 2 ;;
        --timeout) timeout=$2; shift 2 ;;
        --update) update=yes; shift ;;
        --) shift; break ;;
        -*) echo "run.sh: unknown option $1" >&2; exit 2 ;;
        *) break ;;
    esac
done
case $build in /*) ;; *) build=$root/$build ;; esac

TEST262=${TEST262:-$root/build/test262}
"$here/fetch.sh" "$TEST262"
TINYSCRIPT=${TINYSCRIPT:-$build/tinyscript}
test -x "$TINYSCRIPT" || { echo "run.sh: no $TINYSCRIPT; build Tinyscript first" >&2; exit 2; }
output=$build/test262
mkdir -p "$output"
TEST262_SCRATCH=$output/scratch
rm -rf "$TEST262_SCRATCH"
TEST262_TIMEOUT=$timeout
# The skip table, validated and read once for every worker.
SXML=${SXML:-sxml}
"$SXML" validate --schema="$here/skips.xsd" "$here/skips.xml" > /dev/null ||
    { echo "run.sh: $here/skips.xml is not valid against skips.xsd" >&2; exit 2; }
TEST262_SKIPS=$output/skips.tsv
"$SXML" xquery --context-item="$here/skips.xml" "$here/skips.xq" > "$TEST262_SKIPS" ||
    { echo "run.sh: could not read $here/skips.xml" >&2; exit 2; }
export TINYSCRIPT TEST262 TEST262_SCRATCH TEST262_TIMEOUT TEST262_SKIPS SXML

# The tests to run, relative to test/, sorted.
(
    cd "$TEST262/test"
    if test $# -eq 0; then
        set -- annexB built-ins harness intl402 language staging
    fi
    for pattern in "$@"; do
        pattern=${pattern#test/}
        # Unquoted on purpose: the pattern may be a glob.
        for match in $pattern; do
            test -e "$match" || { echo "run.sh: no test262 path $match" >&2; exit 2; }
            find "$match" -name '*.js' ! -name '*_FIXTURE.js'
        done
    done
) | sed 's|^\./||' | LC_ALL=C sort -u > "$output/tests.txt"
total=$(wc -l < "$output/tests.txt")
test "$total" -gt 0 || { echo "run.sh: no tests to run" >&2; exit 2; }
echo "test262: running $total tests with $jobs processes" >&2

tr '\n' '\0' < "$output/tests.txt" |
    xargs -0 -n 50 -P "$jobs" sh "$here/run-one.sh" > "$output/results.unsorted"
LC_ALL=C sort "$output/results.unsorted" > "$output/results.tsv"
rm -f "$output/results.unsorted"
rm -rf "$TEST262_SCRATCH"

# Summaries: per directory (built-ins/X, language/Y), per features: tag, and
# per specification feature (features.tsv maps directories to them).
awk -F '\t' '
    function directory(path,   part, n) {
        n = split(path, part, "/")
        return n >= 3 ? part[1] "/" part[2] : part[1]
    }
    { key = directory($1); count[key, $2]++; seen[key] = 1 }
    END {
        print "directory\trun\tpass\tfail\tskip\tpass%"
        for (key in seen) {
            run = count[key, "pass"] + count[key, "fail"]
            printf "%s\t%d\t%d\t%d\t%d\t%.1f\n", key, run, count[key, "pass"], count[key, "fail"],
                count[key, "skip"], run ? 100 * count[key, "pass"] / run : 0
        }
    }' "$output/results.tsv" | { read -r header; echo "$header"; LC_ALL=C sort; } > "$output/summary-directories.tsv"
awk -F '\t' '
    {
        n = split($4, tag, ",")
        if (n == 0) { tag[1] = "(none)"; n = 1 }
        for (i = 1; i <= n; i++) { count[tag[i], $2]++; seen[tag[i]] = 1 }
    }
    END {
        print "feature\trun\tpass\tfail\tskip\tpass%"
        for (key in seen) {
            run = count[key, "pass"] + count[key, "fail"]
            printf "%s\t%d\t%d\t%d\t%d\t%.1f\n", key, run, count[key, "pass"], count[key, "fail"],
                count[key, "skip"], run ? 100 * count[key, "pass"] / run : 0
        }
    }' "$output/results.tsv" | { read -r header; echo "$header"; LC_ALL=C sort; } > "$output/summary-features.tsv"
awk -F '\t' '
    FNR == NR {
        if ($0 ~ /^#/ || NF < 2) next
        prefix[++prefixes] = $1; key[prefixes] = $2
        next
    }
    {
        best = 0; found = ""
        for (i = 1; i <= prefixes; i++) {
            p = prefix[i]
            if ((substr($1, 1, length(p)) == p) && (length($1) == length(p) || substr($1, length(p) + 1, 1) == "/") && length(p) > best) {
                best = length(p); found = key[i]
            }
        }
        if (found == "") found = "(unmapped)"
        count[found, $2]++; seen[found] = 1
    }
    END {
        print "specification feature\trun\tpass\tfail\tskip\tpass%"
        for (k in seen) {
            run = count[k, "pass"] + count[k, "fail"]
            printf "%s\t%d\t%d\t%d\t%d\t%.1f\n", k, run, count[k, "pass"], count[k, "fail"],
                count[k, "skip"], run ? 100 * count[k, "pass"] / run : 0
        }
    }' "$here/features.tsv" "$output/results.tsv" |
    { read -r header; echo "$header"; LC_ALL=C sort; } > "$output/summary-specification.tsv"

# Compare with the expected-failure list.
list=$here/expected-failures.txt
test -f "$list" || : > "$list"
grep -v -e '^#' -e '^[[:space:]]*$' "$list" | LC_ALL=C sort -u > "$output/expected.txt"
awk -F '\t' '$2 == "fail" { print $1 }' "$output/results.tsv" | LC_ALL=C sort > "$output/failed.txt"
awk -F '\t' '$2 == "pass" { print $1 }' "$output/results.tsv" | LC_ALL=C sort > "$output/passed.txt"
LC_ALL=C comm -23 "$output/failed.txt" "$output/expected.txt" > "$output/unexpected-failures.txt"
LC_ALL=C comm -12 "$output/passed.txt" "$output/expected.txt" > "$output/unexpected-passes.txt"
awk -F '\t' '$2 == "skip" { print $1 }' "$output/results.tsv" | LC_ALL=C sort > "$output/skipped.txt"
LC_ALL=C comm -12 "$output/skipped.txt" "$output/expected.txt" > "$output/listed-skips.txt"

if test "$update" = yes; then
    # Keep the entries this run did not cover, replace the rest with its failures.
    { LC_ALL=C comm -23 "$output/expected.txt" "$output/tests.txt"; cat "$output/failed.txt"; } |
        LC_ALL=C sort -u > "$output/expected.new"
    # Group by directory, each group headed by a comment with its reasons. A group
    # this run did not touch keeps its old header; one it ran whole is recomputed;
    # one it ran in part gets its new count and the reasons of the tests it ran.
    awk -F '\t' '
        FILENAME == ARGV[1] {
            if ($0 ~ /^# [^:]+: [0-9]+ failing/) { g = $0; sub(/^# /, "", g); sub(/:.*/, "", g); header[g] = $0 }
            next
        }
        FILENAME == ARGV[2] { reason[$1] = $3; detail[$1] = $5; next }
        FILENAME == ARGV[3] { n = split($0, part, "/"); ran[n >= 3 ? part[1] "/" part[2] : part[1]] = 1; next }
        {
            n = split($0, part, "/")
            group = n >= 3 ? part[1] "/" part[2] : part[1]
            if (group != current) { flush(); current = group }
            members[++size] = $0
            if ($0 in reason) { classes[reason[$0]]++; covered++ } else missing++
            d = detail[$0]
            sub(/:[0-9]+:/, ":", d)
            if (d != "") details[d]++
        }
        function flush(   i, text, r, best, top) {
            if (size == 0) return
            if (!(current in ran) && (current in header)) {
                print header[current]
            } else {
                text = ""
                for (r in classes) text = text (text == "" ? "" : ", ") r " " classes[r]
                best = 0; top = ""
                for (r in details) if (details[r] > best) { best = details[r]; top = r }
                if (missing > 0) text = covered " run now: " (text == "" ? "none" : text) "; " missing " not run"
                printf "# %s: %d failing (%s)%s\n", current, size, text, top == "" ? "" : "; most often " top
            }
            for (i = 1; i <= size; i++) print members[i]
            print ""
            size = 0; covered = 0; missing = 0; split("", classes); split("", details)
        }
        END { flush() }
    ' "$list" "$output/results.tsv" "$output/tests.txt" "$output/expected.new" > "$output/expected.grouped"
    {
        echo "# test262 tests Tinyscript fails in strict mode, at the commit pin.txt names."
        echo "# run.sh fails when a test not listed here fails, or a listed test passes or is"
        echo "# skipped (skips.xml);"
        echo "# rewrite it with run.sh --update in the commit that changes the outcome."
        echo
        cat "$output/expected.grouped"
    } > "$list"
    rm -f "$output/expected.new" "$output/expected.grouped"
fi

# The counts: a failure the list names is an expected failure; skips by reason.
awk -F '\t' '
    FILENAME == ARGV[1] { listed[$1] = 1; next }
    $2 == "fail" && ($1 in listed) { count["expected"]++; next }
    { count[$2]++ }
    $2 == "skip" { reasons[$3]++ }
    END {
        run = count["pass"] + count["fail"] + count["expected"]
        printf "test262: %d run, %d pass, %d fail, %d expected failure, %d skipped (%.1f%% of run pass)\n",
            run, count["pass"], count["fail"], count["expected"], count["skip"], run ? 100 * count["pass"] / run : 0
        for (r in reasons) printf "test262: skipped %s %d\n", r, reasons[r] | "LC_ALL=C sort"
    }' "$output/expected.txt" "$output/results.tsv" >&2
echo "test262: results in $output/results.tsv, summaries in $output/summary-*.tsv" >&2
unexpected=$(wc -l < "$output/unexpected-failures.txt")
passes=$(wc -l < "$output/unexpected-passes.txt")
skipped=$(wc -l < "$output/listed-skips.txt")
if test "$update" = yes; then
    echo "test262: rewrote $list" >&2
    exit 0
fi
if test "$unexpected" -gt 0 || test "$passes" -gt 0 || test "$skipped" -gt 0; then
    echo "test262: $unexpected failures not in expected-failures.txt, $passes listed tests pass, $skipped listed tests are skipped:" >&2
    sed 's/^/  fails: /' "$output/unexpected-failures.txt" | head -50 >&2
    sed 's/^/  passes: /' "$output/unexpected-passes.txt" | head -50 >&2
    sed 's/^/  skipped: /' "$output/listed-skips.txt" | head -50 >&2
    echo "test262: see $output/unexpected-*.txt; run.sh --update rewrites the list" >&2
    exit 1
fi
echo "test262: the failures equal the expected-failure list" >&2
