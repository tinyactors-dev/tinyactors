#!/bin/sh
set -eu
case "$(uname -s)" in Linux) platform=linux;; Darwin) platform=macos;; *) echo 'Install TinyActors CLI 0.4.0 manually on this platform.' >&2; exit 1;; esac
case "$(uname -m)" in x86_64|amd64) architecture=x86_64;; arm64|aarch64) architecture=aarch64;; *) echo 'Unsupported architecture' >&2; exit 1;; esac
artifact="tinyactors-core-0.4.0-${architecture}-${platform}.tar.gz"
base=https://github.com/tinyactors-dev/tinyactors-core/releases/download/v0.4.0
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL "$base/$artifact" -o "$work/$artifact"
curl -fsSL "$base/SHA256SUMS" -o "$work/SHA256SUMS"
(cd "$work"; if command -v sha256sum >/dev/null; then grep " $artifact\$" SHA256SUMS | sha256sum -c -; else grep " $artifact\$" SHA256SUMS | shasum -a 256 -c -; fi)
tar -xzf "$work/$artifact" -C "$work"
mkdir -p .tools
cp "$work/tinyactors-core-0.4.0-${architecture}-${platform}/bin/tinyactors" .tools/tinyactors
chmod +x .tools/tinyactors
.tools/tinyactors version
