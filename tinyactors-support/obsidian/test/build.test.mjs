// The build: dist/ as tinyactors-support serves it at /obsidian/, every file
// of the release under its hash, and a main.js Obsidian can load.
import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { readFileSync, existsSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { loadPlugin } from "./harness.mjs";

const here = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const dist = resolve(here, "dist");
const sha256 = (bytes) => createHash("sha256").update(bytes).digest("hex");

test("the build writes the plugin, its release by hash, the rescue and the sign-in's pages", () => {
  execFileSync(process.execPath, [resolve(here, "build.mjs"), "--server", "https://support.example"], { stdio: "ignore" });
  const latest = readFileSync(resolve(dist, "latest.json"), "utf8");
  assert.equal(readFileSync(resolve(dist, "plugin/release.json"), "utf8"), latest);
  const release = JSON.parse(latest);
  assert.match(release.version, /^[0-9a-f]{12}$/);
  assert.deepEqual(Object.keys(release.files).sort(),
    ["login.scxml", "main.js", "manifest.json", "publication.scxml", "styles.css", "tinyactors.wasm", "updater.scxml"]);
  for (const [name, file] of Object.entries(release.files)) {
    const bytes = readFileSync(resolve(dist, "plugin", name));
    assert.equal(sha256(bytes), file.sha256, name);
    assert.equal(bytes.length, file.bytes, name);
    assert.deepEqual(readFileSync(resolve(dist, "files", file.sha256)), bytes, name);
  }
  for (const name of ["rescue/main.js", "rescue/manifest.json", "callback.html"]) assert.ok(existsSync(resolve(dist, name)), name);
  const client = JSON.parse(readFileSync(resolve(dist, "client.json"), "utf8"));
  assert.equal(client.client_id, "https://support.example/obsidian/client.json");
  assert.deepEqual(client.redirect_uris, ["https://support.example/obsidian/callback"]);
  assert.equal(JSON.parse(readFileSync(resolve(dist, "plugin/manifest.json"), "utf8")).id, "tinyactors-news");
});

test("the bundle loads in Obsidian's place and registers every command", async () => {
  const Plugin = loadPlugin(resolve(dist, "plugin/main.js"));
  const commands = [];
  const handlers = {};
  const plugin = new Plugin();
  Object.assign(plugin, {
    app: { workspace: { onLayoutReady: () => {}, on: () => ({}) } },
    manifest: { id: "tinyactors-news", dir: ".obsidian/plugins/tinyactors-news" },
    loadData: async () => null,
    saveData: async () => {},
    addSettingTab: () => {},
    registerObsidianProtocolHandler: (action, handler) => (handlers[action] = handler),
    addRibbonIcon: () => {},
    addCommand: (command) => commands.push(command.id),
    registerView: () => {},
    registerEvent: () => {}
  });
  await plugin.onload();
  assert.equal(typeof handlers["tinyactors-news"], "function");
  assert.deepEqual(commands.sort(), [
    "cancel-publishing", "check-for-updates", "go-back", "import-posts", "insert-image", "new-post", "new-post-tinyscript", "open-news-panel", "open-on-site",
    "publish-note", "set-mood-image", "set-share-image", "sign-in", "sign-out", "unpublish-note"
  ]);
  assert.equal(plugin.settings.newsFolder, "News");
  assert.equal(plugin.settings.server, "https://mcp.tinyactors.dev");
});
