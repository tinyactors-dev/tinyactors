#!/usr/bin/env bash
# Install (or update) tinyactors news into an Obsidian vault, from this
# checkout:
#
#   tinyactors-support/obsidian/install.sh ~/Documents/Notes
#
# Builds the plugin (build.mjs, with the node of mise.toml), then copies
# dist/plugin/ (main.js, tinyactors.wasm, the charts, manifest.json,
# styles.css, release.json) into <vault>/.obsidian/plugins/tinyactors-news/,
# and the rescue plugin beside it. The plugin's settings (data.json) are left
# alone, so updating keeps them. Then, in Obsidian: Settings -> Community
# plugins -> turn on "tinyactors news" (Obsidian may ask you to reload
# plugins first). From then on the plugin updates itself from the server.
set -euo pipefail
vault=${1:?usage: obsidian/install.sh <path to vault>}
[[ -d $vault/.obsidian ]] || { echo "$vault is not an Obsidian vault (no .obsidian/)" >&2; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
dest=$vault/.obsidian/plugins/tinyactors-news
mkdir -p "$dest"
(cd "$here" && npm ci --silent && node build.mjs)
cp "$here/dist/plugin/"* "$dest/"
# The rescue plugin: never updated, so it can put back an earlier version when
# an update broke the plugin itself. Turn it on once, next to the plugin.
rescue=$vault/.obsidian/plugins/tinyactors-news-rescue
mkdir -p "$rescue"
cp "$here/dist/rescue/main.js" "$here/dist/rescue/manifest.json" "$rescue/"
echo "installed $(grep -o '"version": *"[^"]*"' "$dest/release.json" | head -1) into $dest"
# Obsidian keeps running the copy it loaded; new files on disk change nothing
# until the plugin is loaded again.
echo "Obsidian runs the version it loaded: restart it, or turn the plugin off and on in"
echo "Settings -> Community plugins, before using the new one."
