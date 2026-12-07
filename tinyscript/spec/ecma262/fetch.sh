#!/bin/sh
# Fetch tc39/ecma262's spec.html at the commit pin.txt names into spec/ecma262/spec.html (or $1).
# Pass --update to advance pin.txt to the latest tc39/ecma262 main commit first.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
if [ "${1:-}" = "--update" ]; then
    shift
    repository=$(awk '$1 == "repository" { print $2 }' "$here/pin.txt")
    commit=$(git ls-remote "${repository}.git" refs/heads/main | awk '{ print $1 }')
    today=$(date -u +%Y-%m-%d)
    cat > "$here/pin.txt" <<EOF
# The tc39/ecma262 commit Tinyscript's spec/ecma262/spec.html is pinned to (fetch.sh reads this file).
repository $repository
commit $commit
date $today
EOF
fi
target=${1:-$here/spec.html}
commit=$(awk '$1 == "commit" { print $2 }' "$here/pin.txt")
url="https://raw.githubusercontent.com/tc39/ecma262/${commit}/spec.html"
tmp="${target}.tmp.$$"
trap 'rm -f "$tmp"' EXIT
curl -fsSL -o "$tmp" "$url"
mv "$tmp" "$target"
trap - EXIT
printf 'ecma262: fetched %s (%s)\n' "$target" "$commit"
