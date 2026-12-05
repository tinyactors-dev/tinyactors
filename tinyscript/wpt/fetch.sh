#!/bin/sh
# Fetch the Web Platform Tests' data files at the commit pin.txt names into build/wpt (or $1): a
# shallow, blobless fetch and a sparse checkout of pin.txt's paths. Idempotent: a checkout already at
# the pinned commit with the pinned paths is left alone.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
target=${1:-$root/build/wpt}
repository=$(awk '$1 == "repository" { print $2 }' "$here/pin.txt")
commit=$(awk '$1 == "commit" { print $2 }' "$here/pin.txt")
paths=$(awk '$1 == "path" { print $2 }' "$here/pin.txt")
if test -d "$target/.git" &&
   test "$(git -C "$target" rev-parse HEAD 2>/dev/null)" = "$commit" &&
   test "$(git -C "$target" sparse-checkout list)" = "$paths"; then
    exit 0
fi
mkdir -p "$target"
git -C "$target" init -q
git -C "$target" remote remove origin 2>/dev/null || true
git -C "$target" remote add origin "$repository"
git -C "$target" fetch -q --depth 1 --filter=blob:none origin "$commit"
# shellcheck disable=SC2086 # One path per word.
git -C "$target" sparse-checkout set --no-cone $paths
git -C "$target" checkout -q --force FETCH_HEAD
test "$(git -C "$target" rev-parse HEAD)" = "$commit"
