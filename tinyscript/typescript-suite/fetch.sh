#!/bin/sh
# Fetch TypeScript's conformance tests (tests/cases/conformance of
# microsoft/TypeScript) at the commit typescript-suite/pin.txt names, into
# $BUILD/typescript-suite/TypeScript (BUILD defaults to build): a blobless,
# sparse checkout of that directory only.
#
# Idempotent: a checkout already at the pinned commit is left as it is.
#
# Usage: typescript-suite/fetch.sh     (from anywhere)
# Environment: BUILD.
set -eu
cd "$(dirname "$0")/.."
BUILD=${BUILD:-build}
commit=$(cut -d' ' -f1 typescript-suite/pin.txt)
checkout=$BUILD/typescript-suite/TypeScript
if [ -d "$checkout/.git" ] && [ "$(git -C "$checkout" rev-parse HEAD)" = "$commit" ]; then
  echo "typescript-suite: $checkout is at $commit"
  exit 0
fi
rm -rf "$checkout"
mkdir -p "$checkout"
git -C "$checkout" init --quiet
git -C "$checkout" remote add origin https://github.com/microsoft/TypeScript
git -C "$checkout" config extensions.partialClone origin
git -C "$checkout" sparse-checkout set --no-cone tests/cases/conformance
git -C "$checkout" fetch --quiet --depth 1 --filter=blob:none origin "$commit"
git -C "$checkout" checkout --quiet --detach FETCH_HEAD
echo "typescript-suite: $checkout at $commit, $(find "$checkout/tests/cases/conformance" -type f | wc -l) files"
