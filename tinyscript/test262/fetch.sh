#!/bin/sh
# Fetch test262 at the commit pin.txt names into build/test262 (or $1).
# Idempotent: a checkout already at the pinned commit is left alone.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
target=${1:-$root/build/test262}
repository=$(awk '$1 == "repository" { print $2 }' "$here/pin.txt")
commit=$(awk '$1 == "commit" { print $2 }' "$here/pin.txt")
if test -d "$target/.git" &&
   test "$(git -C "$target" rev-parse HEAD 2>/dev/null)" = "$commit"; then
    exit 0
fi
mkdir -p "$target"
git -C "$target" init -q
git -C "$target" remote remove origin 2>/dev/null || true
git -C "$target" remote add origin "$repository"
git -C "$target" fetch -q --depth 1 origin "$commit"
git -C "$target" checkout -q --force FETCH_HEAD
test "$(git -C "$target" rev-parse HEAD)" = "$commit"
