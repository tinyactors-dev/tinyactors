#!/bin/sh
# Install a prebuilt tinyscript release binary from GitHub Releases
# (https://github.com/tinyactors-dev/tinyscript/releases).
#
# Usage:
#   curl -fsSL https://tinyscript.tinyactors.dev/install.sh | sh
#   TINYSCRIPT_INSTALL=/usr/local sh install.sh
#   TINYSCRIPT_VERSION=0.1.0-dev.20261206.1357.gf459590 sh install.sh

set -eu

REPO="tinyactors-dev/tinyscript"
INSTALL_ROOT="${TINYSCRIPT_INSTALL:-$HOME/.local}"
BIN_DIR="$INSTALL_ROOT/bin"

fail() {
  printf 'tinyscript-install: %s\n' "$1" >&2
  exit 1
}

need() {
  command -v "$1" >/dev/null 2>&1 || fail "missing required command: $1"
}

need curl
need tar

case "$(uname -s)" in
  Linux)  OS="linux" ;;
  Darwin) OS="macos" ;;
  *)      fail "unsupported operating system: $(uname -s)" ;;
esac

case "$(uname -m)" in
  x86_64|amd64)   ARCH="x86_64" ;;
  arm64|aarch64)  ARCH="aarch64" ;;
  *)              fail "unsupported architecture: $(uname -m)" ;;
esac

TARGET="${ARCH}-${OS}"

if [ -n "${TINYSCRIPT_VERSION:-}" ]; then
  TAG="v${TINYSCRIPT_VERSION#v}"
  VERSION="${TINYSCRIPT_VERSION#v}"
else
  RELEASES_JSON="$(curl -fsSL -H 'Accept: application/vnd.github+json' \
    "https://api.github.com/repos/${REPO}/releases?per_page=10")" \
    || fail "could not query GitHub releases for ${REPO}"
  ASSET_URL="$(printf '%s\n' "$RELEASES_JSON" \
    | sed -n "s/.*\"browser_download_url\"[[:space:]]*:[[:space:]]*\"\([^\"]*-${TARGET}\.tar\.gz\)\".*/\1/p" \
    | head -n 1)"
  [ -n "$ASSET_URL" ] || fail "no release archive found for ${TARGET} in ${REPO}"
  TAG="$(printf '%s\n' "$ASSET_URL" | sed -n 's#.*/download/\([^/]*\)/.*#\1#p')"
  VERSION="${TAG#v}"
fi

ARCHIVE="tinyscript-${VERSION}-${TARGET}.tar.gz"
BASE_URL="https://github.com/${REPO}/releases/download/${TAG}"

TMPDIR="$(mktemp -d)"
trap 'rm -rf "$TMPDIR"' EXIT INT TERM

printf 'Downloading %s (%s)...\n' "$ARCHIVE" "$TAG"
curl -fsSL "${BASE_URL}/${ARCHIVE}" -o "${TMPDIR}/${ARCHIVE}" \
  || fail "failed to download ${BASE_URL}/${ARCHIVE}"

if curl -fsSL "${BASE_URL}/SHA256SUMS" -o "${TMPDIR}/SHA256SUMS" 2>/dev/null; then
  EXPECTED="$(awk -v f="$ARCHIVE" '$2 == f { print $1 }' "${TMPDIR}/SHA256SUMS")"
  if [ -n "$EXPECTED" ]; then
    if command -v sha256sum >/dev/null 2>&1; then
      ACTUAL="$(sha256sum "${TMPDIR}/${ARCHIVE}" | awk '{ print $1 }')"
    elif command -v shasum >/dev/null 2>&1; then
      ACTUAL="$(shasum -a 256 "${TMPDIR}/${ARCHIVE}" | awk '{ print $1 }')"
    else
      ACTUAL=""
    fi
    if [ -n "$ACTUAL" ] && [ "$ACTUAL" != "$EXPECTED" ]; then
      fail "checksum mismatch for ${ARCHIVE} (expected ${EXPECTED}, got ${ACTUAL})"
    fi
  fi
fi

mkdir -p "${TMPDIR}/extract"
tar -xzf "${TMPDIR}/${ARCHIVE}" -C "${TMPDIR}/extract"

BIN_SRC="$(find "${TMPDIR}/extract" -type f -name tinyscript | head -n 1)"
[ -n "$BIN_SRC" ] || fail "archive ${ARCHIVE} did not contain tinyscript"

mkdir -p "$BIN_DIR"
cp "$BIN_SRC" "${BIN_DIR}/tinyscript"
chmod +x "${BIN_DIR}/tinyscript"

for wasm in tinyscript-runtime.wasm tinyscript-runtime-core.wasm; do
  WASM_SRC="$(find "${TMPDIR}/extract" -type f -name "$wasm" | head -n 1 || true)"
  if [ -n "$WASM_SRC" ]; then
    cp "$WASM_SRC" "${BIN_DIR}/${wasm}"
  fi
done

printf 'Installed tinyscript %s to %s/tinyscript\n' "$VERSION" "$BIN_DIR"
case ":${PATH}:" in
  *":${BIN_DIR}:"*) ;;
  *)
    printf '\nAdd %s to your PATH:\n  export PATH="%s:$PATH"\n' "$BIN_DIR" "$BIN_DIR"
    ;;
esac
