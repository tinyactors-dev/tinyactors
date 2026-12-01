#!/bin/sh
# Regenerate what the sources derive (contracts, profiles, XState machines), run
# the stages named (all when none), and rebuild the dashboard's data.
set -e
cd "$(dirname "$0")/.."
export SXML_BIN="$PWD/.tools/sxml" TINYACTORS_BIN="$PWD/.tools/tinyactors"
mise exec -- node compile-profiles.mjs
mise exec -- node compile-contracts.mjs >/dev/null
mise exec -- node compile-xstate.mjs >/dev/null
mise exec -- node run-stages.mjs "$@" | grep -v '^pass' || true
python3 build-progress.py
