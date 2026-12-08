#!/bin/sh
# install.sh: fetch a tinyscript release from GitHub Releases and install it
# into a prefix. Runs from a laptop, including through `curl | sh`.
#
# Usage:
#   curl -fsSL https://tinyscript.tinyactors.dev/install.sh | sh
#   sh install.sh [--prefix DIR] [--version VER] [--repo OWNER/REPO]
#                 [--from-file TARBALL]
#
#   --prefix DIR      install root (default: $TINYSCRIPT_INSTALL, else $HOME/.local)
#   --version VER     release version (default: $TINYSCRIPT_VERSION, else the
#                     newest release, development snapshots included)
#   --repo OWNER/REPO GitHub repository (default: tinyactors-dev/tinyscript)
#   --from-file FILE  install from a local tarball, without the network
#
# It installs <prefix>/bin/tinyscript, with the runtimes build --target
# wasm-host links with built in (--runtime full and core).
set -eu

PREFIX="${TINYSCRIPT_INSTALL:-${HOME:-}/.local}"
VERSION="${TINYSCRIPT_VERSION:-}"
REPO="tinyactors-dev/tinyscript"
FROM_FILE=""

die() { printf 'tinyscript-install: %s\n' "$*" >&2; exit 1; }
log() { printf 'tinyscript-install: %s\n' "$*" >&2; }
have() { command -v "$1" >/dev/null 2>&1; }

while [ $# -gt 0 ]; do
  case "$1" in
    --prefix)      [ $# -ge 2 ] || die "--prefix needs an argument"; PREFIX="$2"; shift 2 ;;
    --prefix=*)    PREFIX="${1#--prefix=}"; shift ;;
    --version)     [ $# -ge 2 ] || die "--version needs an argument"; VERSION="$2"; shift 2 ;;
    --version=*)   VERSION="${1#--version=}"; shift ;;
    --repo)        [ $# -ge 2 ] || die "--repo needs an argument"; REPO="$2"; shift 2 ;;
    --repo=*)      REPO="${1#--repo=}"; shift ;;
    --from-file)   [ $# -ge 2 ] || die "--from-file needs an argument"; FROM_FILE="$2"; shift 2 ;;
    --from-file=*) FROM_FILE="${1#--from-file=}"; shift ;;
    -h|--help)     sed -n '2,17p' "$0" 2>/dev/null | sed 's/^# \{0,1\}//'; exit 0 ;;
    *)             die "unknown argument: $1 (try --help)" ;;
  esac
done
[ -n "$PREFIX" ] || die "--prefix must not be empty"
BIN_DIR="$PREFIX/bin"

have tar || die "tar is required but was not found"

# fetch URL FILE, or fetch URL to standard output: curl or wget.
fetch() {
  if have curl; then
    if [ $# -ge 2 ]; then curl -fsSL -o "$2" "$1"; else curl -fsSL -H 'Accept: application/vnd.github+json' "$1"; fi
  elif have wget; then
    if [ $# -ge 2 ]; then wget -qO "$2" "$1"; else wget -qO - "$1"; fi
  else
    die "need curl or wget to download $1"
  fi
}

TMP="$(mktemp -d)" || die "could not create a temporary directory"
trap 'rm -rf "$TMP"' EXIT INT HUP TERM

if [ -n "$FROM_FILE" ]; then
  [ -f "$FROM_FILE" ] || die "no such file: $FROM_FILE"
  TARBALL="$FROM_FILE"
  log "installing from $TARBALL"
else
  case "$(uname -s)" in
    Linux)  OS=linux ;;
    Darwin) OS=macos ;;
    *)      die "unsupported operating system: $(uname -s)" ;;
  esac
  case "$(uname -m)" in
    x86_64|amd64)  ARCH=x86_64 ;;
    arm64|aarch64) ARCH=aarch64 ;;
    *)             die "unsupported architecture: $(uname -m)" ;;
  esac
  TARGET="$ARCH-$OS"
  if [ -n "$VERSION" ]; then
    VERSION="${VERSION#v}"
    TAG="v$VERSION"
  else
    # The newest release with an archive for this machine; development
    # snapshots are prereleases, which /releases/latest leaves out.
    RELEASES="$(fetch "https://api.github.com/repos/$REPO/releases?per_page=10")" \
      || die "could not query the releases of $REPO"
    URL="$(printf '%s\n' "$RELEASES" \
      | sed -n "s/.*\"browser_download_url\"[[:space:]]*:[[:space:]]*\"\([^\"]*-$TARGET\.tar\.gz\)\".*/\1/p" \
      | head -n 1)"
    [ -n "$URL" ] || die "no release archive for $TARGET in $REPO"
    TAG="$(printf '%s\n' "$URL" | sed -n 's#.*/download/\([^/]*\)/.*#\1#p')"
    VERSION="${TAG#v}"
  fi
  ARCHIVE="tinyscript-$VERSION-$TARGET.tar.gz"
  BASE="https://github.com/$REPO/releases/download/$TAG"
  TARBALL="$TMP/$ARCHIVE"
  log "downloading $ARCHIVE ($TAG)"
  fetch "$BASE/$ARCHIVE" "$TARBALL" || die "download failed (is the release published?): $BASE/$ARCHIVE"
  [ -s "$TARBALL" ] || die "downloaded an empty file from $BASE/$ARCHIVE"
  if fetch "$BASE/SHA256SUMS" "$TMP/SHA256SUMS" 2>/dev/null; then
    EXPECTED="$(awk -v f="$ARCHIVE" '$2 == f || $2 == "*" f { print $1 }' "$TMP/SHA256SUMS")"
    ACTUAL=""
    if have sha256sum; then ACTUAL="$(sha256sum "$TARBALL" | awk '{ print $1 }')"
    elif have shasum; then ACTUAL="$(shasum -a 256 "$TARBALL" | awk '{ print $1 }')"
    fi
    if [ -n "$EXPECTED" ] && [ -n "$ACTUAL" ] && [ "$ACTUAL" != "$EXPECTED" ]; then
      die "checksum mismatch for $ARCHIVE (expected $EXPECTED, got $ACTUAL)"
    fi
  fi
fi

mkdir -p "$TMP/extract"
tar xzf "$TARBALL" -C "$TMP/extract" || die "could not extract $TARBALL"
# The tarball unpacks to one directory, tinyscript-<version>-<target>/.
TOP=""
for d in "$TMP/extract"/*/; do
  [ -d "$d" ] || continue
  [ -z "$TOP" ] || die "unexpected tarball layout: more than one top-level directory"
  TOP="$d"
done
[ -n "$TOP" ] || die "unexpected tarball layout: no top-level directory"
[ -f "$TOP/bin/tinyscript" ] || die "the tarball has no bin/tinyscript; is this a tinyscript release?"

mkdir -p "$BIN_DIR" || die "could not create $BIN_DIR"
cp "$TOP/bin/tinyscript" "$BIN_DIR/tinyscript" || die "could not copy tinyscript into $BIN_DIR"
chmod +x "$BIN_DIR/tinyscript"

log "installed tinyscript ${VERSION:-from $TARBALL} into $BIN_DIR/tinyscript"
case ":${PATH:-}:" in
  *":$BIN_DIR:"*) : ;;
  *) log "add $BIN_DIR to your PATH:"
     log "  export PATH=\"$BIN_DIR:\$PATH\"" ;;
esac
log "try: tinyscript -p '6 * 7'"
