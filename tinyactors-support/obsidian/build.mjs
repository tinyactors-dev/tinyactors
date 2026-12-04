#!/usr/bin/env node
// Builds the plugin into obsidian/dist/, which tinyactors-support serves at
// /obsidian/ and install.sh copies into a vault:
//
//   plugin/            what Obsidian loads, the plugin's folder in a vault:
//     main.js          src/ and @tinyactors/wasm in one CommonJS file, as
//                      Obsidian loads plugins
//     tinyactors.wasm  the actor host, which main.js reads from beside itself
//     *.scxml          the charts: behaviour, read at run time, so a release
//                      that changes only these is installed without a reload
//     manifest.json, styles.css
//     release.json     the release: its version, the commit it was built
//                      from, and every file above with its SHA-256
//   latest.json        the same release.json: what the updater asks for
//   files/<sha256>     every file of the release by its hash, which the
//                      updater fetches and checks
//   rescue/            the rescue plugin: main.js, manifest.json
//   client.json        the plugin's OAuth client metadata document; its URL
//                      is the client_id
//   callback.html      the redirect URI's page (served at /obsidian/callback):
//                      hands the code to obsidian://tinyactors-news
//
//   node obsidian/build.mjs [--server https://mcp.tinyactors.dev]

import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { copyFileSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { createRequire } from "node:module";
import { parseArgs } from "node:util";
import { build } from "esbuild";

const here = dirname(fileURLToPath(import.meta.url));
const { values } = parseArgs({ options: { server: { type: "string", default: "https://mcp.tinyactors.dev" } } });
const server = values.server.replace(/\/+$/, "");
const dist = resolve(here, "dist");
const plugin = resolve(dist, "plugin");
rmSync(dist, { recursive: true, force: true });
for (const dir of [plugin, resolve(dist, "files"), resolve(dist, "rescue")]) mkdirSync(dir, { recursive: true });

await build({
  entryPoints: [resolve(here, "src/main.js")],
  outfile: resolve(plugin, "main.js"),
  bundle: true,
  platform: "browser",
  format: "cjs",
  target: "es2022",
  // Obsidian provides it; everything else goes into the bundle.
  external: ["obsidian"],
  // @tinyactors/wasm reads import.meta.url to find tinyactors.wasm when it
  // is given no bytes. The plugin always gives it the bytes, and a classic
  // script has no import.meta, so say so here rather than let the build
  // write this machine's paths into the bundle.
  define: { "import.meta.url": JSON.stringify("app://obsidian.md/plugins/tinyactors-news/main.js") },
  logLevel: "warning"
});

const wasm = createRequire(import.meta.url).resolve("@tinyactors/wasm/tinyactors.wasm");
copyFileSync(wasm, resolve(plugin, "tinyactors.wasm"));
for (const chart of readdirSync(resolve(here, "charts")).filter((n) => n.endsWith(".scxml")))
  copyFileSync(resolve(here, "charts", chart), resolve(plugin, chart));
for (const name of ["manifest.json", "styles.css"]) copyFileSync(resolve(here, name), resolve(plugin, name));

// The release: what is in it, and where it came from.
const files = {};
for (const name of readdirSync(plugin).sort()) {
  const bytes = readFileSync(resolve(plugin, name));
  const sha256 = createHash("sha256").update(bytes).digest("hex");
  files[name] = { sha256, bytes: bytes.length };
  writeFileSync(resolve(dist, "files", sha256), bytes);
}
const version = createHash("sha256")
  .update(Object.entries(files).map(([name, file]) => `${name} ${file.sha256}\n`).join(""))
  .digest("hex")
  .slice(0, 12);
const git = (...args) => {
  try {
    return execFileSync("git", args, { cwd: here, stdio: ["ignore", "pipe", "ignore"] }).toString().trim();
  } catch {
    return "";
  }
};
// The last commit that touched the plugin: what changed, in its own words.
const [commit = "", date = "", message = ""] = git("log", "-1", "--format=%h%x00%cI%x00%s", "--", ".").split("\0");
const release = JSON.stringify({ version, commit, date, message, files }, null, 2) + "\n";
writeFileSync(resolve(plugin, "release.json"), release);
writeFileSync(resolve(dist, "latest.json"), release);

for (const name of ["main.js", "manifest.json"]) copyFileSync(resolve(here, "rescue", name), resolve(dist, "rescue", name));
writeFileSync(resolve(dist, "client.json"), readFileSync(resolve(here, "web/client.json.in"), "utf8").replaceAll("@SERVER@", server));
copyFileSync(resolve(here, "web/callback.html"), resolve(dist, "callback.html"));

console.log(`built ${version} in ${dist}: ${Object.entries(files).map(([n, f]) => `${n} ${(f.bytes / 1024).toFixed(0)} KB`).join(", ")}`);
