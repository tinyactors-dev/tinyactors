#!/bin/sh
# Run the Web Platform Tests' data files with Tinyscript and compare the failures with
# expected-failures.txt.
#
#   wpt/run.sh [options] [suite...]
#
# A suite (suites.txt) is a pinned data file, a JSON array or a script declaring a constant, and a
# driver whose check(data, index) answers "ok" or what went wrong for one entry. Each entry runs as a program of its own, so a
# refusal or a crash fails that entry only. With no suite named, every suite runs. Options:
#   --build DIR    Tinyscript's build directory (default build/wpt-run, or $BUILD);
#                  results go to DIR/wpt/
#   --jobs N       parallel processes (default 2)
#   --update       rewrite expected-failures.txt with this run's failures
#                  (for the suites this run covers; other entries are kept)
#
# Exits nonzero when an entry fails that the list does not name, or an entry the list names passes:
# the list only shrinks, and changes with the fix. An entry is named suite/index.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
build=${BUILD:-build/wpt-run}
jobs=2
update=no
while test $# -gt 0; do
    case $1 in
        --build) build=$2; shift 2 ;;
        --jobs) jobs=$2; shift 2 ;;
        --update) update=yes; shift ;;
        --) shift; break ;;
        -*) echo "run.sh: unknown option $1" >&2; exit 2 ;;
        *) break ;;
    esac
done
case $build in /*) ;; *) build=$root/$build ;; esac
"$here/fetch.sh"
data=$root/build/wpt
TINYSCRIPT=${TINYSCRIPT:-$build/tinyscript}
test -x "$TINYSCRIPT" || { echo "run.sh: no $TINYSCRIPT; build Tinyscript first" >&2; exit 2; }
output=$build/wpt
rm -rf "$output"
mkdir -p "$output"
test $# -gt 0 || set -- $(awk '!/^#/ && NF { print $1 }' "$here/suites.txt")

# One directory per entry: index.js calls the driver on the data, which is the JSON as a module; the
# entry's data.js and driver.js are links to the suite's.
for suite in "$@"; do
    line=$(awk -v s="$suite" '$1 == s' "$here/suites.txt")
    test -n "$line" || { echo "run.sh: no suite $suite" >&2; exit 2; }
    file=$(echo "$line" | awk '{ print $2 }')
    driver=$(echo "$line" | awk '{ print $3 }')
    constant=$(echo "$line" | awk '{ print $4 }')
    shared=$output/$suite
    mkdir -p "$shared"
    if test -n "$constant"; then
        { cat "$data/$file"; printf '\nexport default %s;\n' "$constant"; } > "$shared/data.js"
    else
        { printf 'export default '; cat "$data/$file"; printf ';\n'; } > "$shared/data.js"
    fi
    cp "$here/$driver" "$shared/driver.js"
    mkdir -p "$shared/count"
    ln -s ../data.js "$shared/count/data.js"
    ln -s ../driver.js "$shared/count/driver.js"
    printf 'import data from "./data.js";\nimport * as driver from "./driver.js";\nexport function main() { return driver.count ? driver.count(data) : data.length; }\n' > "$shared/count/index.js"
    count=$("$TINYSCRIPT" run --raw "$shared/count")
    index=0
    while test "$index" -lt "$count"; do
        mkdir -p "$shared/$index"
        ln -s ../data.js "$shared/$index/data.js"
        ln -s ../driver.js "$shared/$index/driver.js"
        printf 'import data from "./data.js";\nimport { check } from "./driver.js";\nexport function main() { return check(data, %d); }\n' \
            "$index" > "$shared/$index/index.js"
        echo "$suite $index"
        index=$((index + 1))
    done
done > "$output/entries.txt"

# Each entry: its result is "ok", or its answer or the run's first line of error.
export TINYSCRIPT output
xargs -P "$jobs" -L 1 sh -c '
    answer=$("$TINYSCRIPT" run --raw "$output/$0/$1" 2>&1 | head -1)
    case $answer in ok) state=pass ;; *) state=fail ;; esac
    printf "%s/%s\t%s\t%s\n" "$0" "$1" "$state" "$answer"' < "$output/entries.txt" | sort -t/ -k1,1 -k2,2n > "$output/results.tsv"

suites=$(awk '{ print $1 }' "$output/entries.txt" | sort -u)
# The list's entries of the suites this run covers (in_run 1), or of the others (in_run 0).
in_run() { awk -v list="$suites" -v keep="$1" 'BEGIN { n = split(list, s, "\n"); for (i = 1; i <= n; i++) run[s[i]] = 1 }
    { split($1, part, "/") } (part[1] in run) == keep'; }
awk -F '\t' '$2 == "fail" { print $1 }' "$output/results.tsv" | sort > "$output/failed.txt"
{ grep -v '^#' "$here/expected-failures.txt" || true; } | in_run 1 | sort > "$output/expected.txt"
comm -23 "$output/failed.txt" "$output/expected.txt" > "$output/unexpected-failures.txt"
comm -13 "$output/failed.txt" "$output/expected.txt" > "$output/unexpected-passes.txt"
total=$(wc -l < "$output/results.tsv")
failed=$(wc -l < "$output/failed.txt")
echo "wpt: $total entries, $((total - failed)) pass, $failed fail; results in $output/results.tsv"
if test "$update" = yes; then
    { grep '^#' "$here/expected-failures.txt" || true
      { { grep -v '^#' "$here/expected-failures.txt" || true; } | in_run 0; cat "$output/failed.txt"; } |
          sort -t/ -k1,1 -k2,2n; } > "$output/expected-failures.new"
    mv "$output/expected-failures.new" "$here/expected-failures.txt"
    echo "wpt: rewrote $here/expected-failures.txt"
    exit 0
fi
status=0
if test -s "$output/unexpected-failures.txt"; then
    echo "wpt: failures not in expected-failures.txt:"; grep -F -f "$output/unexpected-failures.txt" "$output/results.tsv" | head -50
    status=1
fi
if test -s "$output/unexpected-passes.txt"; then
    echo "wpt: listed entries that pass (remove them from the list):"; cat "$output/unexpected-passes.txt"
    status=1
fi
exit $status
