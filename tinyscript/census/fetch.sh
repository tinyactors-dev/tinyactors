#!/bin/sh
# Fetch the corpus: each <project> of the specification's <corpus> element at
# its pinned commit, shallow, into $BUILD/corpus/<project-id> (BUILD defaults
# to build). The ids, repositories and commits are read from
# spec/tinyscript.xml with sxml (census/projects.xq), never copied.
#
# Idempotent: a checkout already at its commit is left as it is. A project
# is taken, in this order, from
#   1. a clone under $CENSUS_MIRROR (any directory name) whose HEAD is the
#      pinned commit, fetched from it locally, to save the network;
#   2. GitHub: the abbreviated commit resolved to its full id through the
#      API (a server fetches only full ids), then fetched at depth 1;
#   3. a blobless clone of the repository, checked out at the commit.
#
# Usage: census/fetch.sh            (from the tinyscript directory)
# Environment: SXML (default: sxml on PATH), BUILD, CENSUS_MIRROR.
set -eu
cd "$(dirname "$0")/.."
SXML=${SXML:-sxml}
BUILD=${BUILD:-build}
corpus=$BUILD/corpus
mkdir -p "$corpus"

projects=$("$SXML" xquery --context-item=spec/tinyscript.xml census/projects.xq)

at_commit() { # directory commit
  [ -d "$1/.git" ] || return 1
  head=$(git -C "$1" rev-parse HEAD 2>/dev/null) || return 1
  case $head in "$2"*) return 0 ;; esac
  return 1
}

from_mirror() { # destination commit
  [ -n "${CENSUS_MIRROR:-}" ] && [ -d "$CENSUS_MIRROR" ] || return 1
  for clone in "$CENSUS_MIRROR"/*/; do
    at_commit "$clone" "$2" || continue
    git -C "$1" fetch --quiet --depth 1 "$(cd "$clone" && pwd)" HEAD &&
      git -C "$1" checkout --quiet --detach FETCH_HEAD && return 0
  done
  return 1
}

from_github() { # destination repository commit
  slug=${2#https://github.com/}
  full=$(curl -fsSL "https://api.github.com/repos/$slug/commits/$3" 2>/dev/null |
         sed -n 's/^  "sha": "\([0-9a-f]\{40\}\)",$/\1/p' | head -n 1)
  [ -n "$full" ] || return 1
  git -C "$1" fetch --quiet --depth 1 origin "$full" &&
    git -C "$1" checkout --quiet --detach FETCH_HEAD
}

from_blobless() { # destination repository commit
  git -C "$1" fetch --quiet --filter=blob:none origin &&
    git -C "$1" checkout --quiet --detach "$3"
}

printf '%s\n' "$projects" | while IFS='	' read -r id repository commit; do
  [ -n "$id" ] || continue
  destination=$corpus/$id
  if at_commit "$destination" "$commit"; then
    echo "$id: at $commit"
    continue
  fi
  rm -rf "$destination"
  git init --quiet "$destination"
  git -C "$destination" remote add origin "$repository"
  if from_mirror "$destination" "$commit"; then how=mirror
  elif from_github "$destination" "$repository" "$commit"; then how=github
  elif from_blobless "$destination" "$repository" "$commit"; then how=blobless
  else echo "$id: cannot fetch $repository at $commit" >&2; exit 1
  fi
  at_commit "$destination" "$commit" || { echo "$id: not at $commit" >&2; exit 1; }
  echo "$id: fetched $commit ($how)"
done
