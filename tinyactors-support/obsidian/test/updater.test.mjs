// The plugin's updater (charts/updater.scxml, src/updates.js) against
// stand-ins for everything it reaches: the server, the plugin's folder and
// Obsidian, on a SimulatedClock, with the chart on @tinyactors/wasm's
// "ecmascript" datamodel as the plugin runs it. Ported from dariohamidi.com's
// test/plugin-updates.test.ts.
import { describe, test, before } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const { tinyactors } = require("../src/actors.js");
const { startUpdater } = require("../src/updates.js");
const CHART = readFileSync(new URL("../charts/updater.scxml", import.meta.url), "utf8");
const PUBLICATION = readFileSync(new URL("../charts/publication.scxml", import.meta.url), "utf8");

before(async () => {
  await tinyactors.init(readFileSync(new URL("../node_modules/@tinyactors/wasm/tinyactors.wasm", import.meta.url)));
});

// ---- releases ------------------------------------------------------------

const enc = new TextEncoder();
const sha = (bytes) => createHash("sha256").update(bytes).digest("hex");
let day = 0;

/** A release as build.mjs makes one, from file contents. */
function release(message, contents) {
  const bytes = {};
  const files = {};
  for (const [name, text] of Object.entries(contents).sort()) {
    bytes[name] = enc.encode(text);
    files[name] = { sha256: sha(bytes[name]), bytes: bytes[name].length };
  }
  const version = sha(enc.encode(Object.entries(files).map(([n, f]) => `${n} ${f.sha256}\n`).join(""))).slice(0, 12);
  day += 1;
  return { release: { version, date: `2026-12-${String(day).padStart(2, "0")}T00:00:00Z`, message, files }, bytes };
}

const base = { "main.js": "code v1", "tinyactors.wasm": "wasm", "manifest.json": "{}", "styles.css": "", "publication.scxml": PUBLICATION };

// ---- the world -----------------------------------------------------------

class Folder {
  files = new Map();
  async read(path) {
    return this.files.get(path.replace(/^\.\//, "")) ?? null;
  }
  async write(path, bytes) {
    this.files.set(path.replace(/^\.\//, ""), bytes);
  }
  async list(dir) {
    const names = new Set();
    for (const path of this.files.keys()) if (path.startsWith(`${dir}/`)) names.add(path.slice(dir.length + 1).split("/")[0]);
    if (names.size === 0) throw new Error("no such folder");
    return [...names].sort();
  }
  async remove(dir) {
    for (const path of [...this.files.keys()]) if (path.startsWith(`${dir}/`)) this.files.delete(path);
  }
  text(path) {
    const bytes = this.files.get(path);
    return bytes ? new TextDecoder().decode(bytes) : null;
  }
  /** As install.sh leaves it: one release, in the folder itself. */
  install(made) {
    for (const [name, bytes] of Object.entries(made.bytes)) this.files.set(name, bytes);
    this.files.set("release.json", enc.encode(JSON.stringify(made.release)));
  }
}

class Site {
  latestRelease = null;
  bytes = new Map();
  down = false;
  failNextFiles = 0;
  corruptFiles = false;
  downloads = [];
  publish(made) {
    this.latestRelease = made.release;
    for (const bytes of Object.values(made.bytes)) this.bytes.set(sha(bytes), bytes);
  }
  latest = async () => {
    if (this.down || !this.latestRelease) throw new Error("unreachable");
    return JSON.parse(JSON.stringify(this.latestRelease));
  };
  file = async (hash) => {
    if (this.down) throw new Error("unreachable");
    if (this.failNextFiles > 0) {
      this.failNextFiles--;
      throw new Error("connection reset");
    }
    this.downloads.push(hash);
    const bytes = this.bytes.get(hash);
    if (!bytes) throw new Error("404");
    return this.corruptFiles ? enc.encode("truncated") : bytes;
  };
}

class Plugin {
  busy = false;
  reloads = 0;
  charts = [];
  reports = [];
  settings = { skip: null, auto: true };
  quiet = () => !this.busy;
  loadCharts = async (charts) => {
    // As the plugin does: compile each, or refuse.
    for (const [name, text] of Object.entries(charts)) tinyactors.compileCharts([{ name, text }], { warningsAsErrors: true }).close();
    this.charts.push(charts);
  };
  reload = () => void this.reloads++;
  remember = async ({ skip }) => void (this.settings.skip = skip);
  report = (data) => void this.reports.push(data);
  last(state) {
    return this.reports.filter((r) => r.state === state).at(-1);
  }
}

const TIMING = { firstCheck: 10_000, interval: 6 * 60 * 60 * 1000, requestTimeout: 60_000 };

async function world(installed) {
  const folder = new Folder();
  folder.install(installed);
  const site = new Site();
  site.publish(installed);
  const plugin = new Plugin();
  const clock = new tinyactors.SimulatedClock();
  const start = () => startUpdater({ chart: CHART, folder, site, plugin, settings: plugin.settings, server: "mcp.tinyactors.dev", clock, timing: TIMING });
  let updater = await start();

  /** Runs until nothing more happens before `ms` have passed. */
  // The updater's I/O (the folder, the hashes) settles in macrotasks: a
  // few rounds of them after every step, and more once the time is up, so
  // an install that started at the last step has finished when run returns.
  const settle = async (rounds) => {
    for (let i = 0; i < rounds; i++) {
      await updater.host.idle();
      await new Promise((r) => setTimeout(r, 0));
    }
  };
  const run = async (ms) => {
    const until = clock.now + ms;
    for (;;) {
      await settle(4);
      const timers = (await updater.actor.get()).timers.map((t) => t.due).filter((d) => d > clock.now);
      const next = Math.min(...timers, until);
      if (next <= clock.now || clock.now >= until) break;
      clock.increment(next - clock.now);
    }
    await settle(20);
  };
  /** What the plugin does when reloaded: a new updater, from the folder as it now is. */
  const restart = async () => {
    updater.close();
    updater = await start();
  };
  return { folder, site, plugin, clock, run, restart, get updater() { return updater; } };
}

const installedVersion = (folder) => JSON.parse(folder.text("release.json")).version;

// ---- scenarios -----------------------------------------------------------

describe("checking", () => {
  test("the installed release is kept under versions/, and an unchanged server changes nothing", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    await w.run(60_000);
    assert.equal(w.folder.text(`versions/${v1.release.version}/main.js`), "code v1");
    assert.equal(w.plugin.last("up-to-date")?.version, v1.release.version);
    assert.deepEqual(w.site.downloads, []);
    w.updater.close();
  });

  test("an unreachable server is reported, and asked again at the next check", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.site.down = true;
    await w.run(60_000);
    assert.ok(w.plugin.last("unreachable"));
    w.site.down = false;
    w.site.publish(release("second", { ...base, "main.js": "code v2" }));
    await w.run(TIMING.interval);
    assert.equal(w.plugin.reloads, 1);
    w.updater.close();
  });
});

describe("updating", () => {
  test("a release that changes only charts is loaded while the plugin runs: no reload", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    const v2 = release("retry faster", { ...base, "publication.scxml": PUBLICATION.replace("2000 * Math.pow", "1000 * Math.pow") });
    w.site.publish(v2);
    await w.run(60_000);
    assert.equal(w.plugin.reloads, 0);
    assert.ok(String(w.plugin.charts.at(-1)?.["publication.scxml"]).includes("1000 * Math.pow"));
    assert.equal(installedVersion(w.folder), v2.release.version);
    assert.ok(String(w.folder.text("publication.scxml")).includes("1000 * Math.pow"));
    // Only the chart was downloaded; the rest came from the installed release.
    assert.deepEqual(w.site.downloads, [v2.release.files["publication.scxml"].sha256]);
    assert.equal(w.plugin.last("updated").version, v2.release.version);
    assert.equal(w.plugin.last("updated").reloaded, false);
    w.updater.close();
  });

  test("a code release waits until nothing is being published, then installs and reloads", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.plugin.busy = true;
    const v2 = release("new processor", { ...base, "main.js": "code v2" });
    w.site.publish(v2);
    await w.run(5 * 60_000);
    assert.ok(w.plugin.last("waiting"));
    assert.equal(w.plugin.reloads, 0);
    assert.equal(w.folder.text("main.js"), "code v1");
    w.plugin.busy = false;
    await w.run(2 * 60_000);
    assert.equal(w.folder.text("main.js"), "code v2");
    assert.equal(w.plugin.reloads, 1);
    await w.restart();
    assert.equal(w.updater.installed.version, v2.release.version);
    w.updater.close();
  });

  test("a download that fails is tried again", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.site.failNextFiles = 2;
    w.site.publish(release("second", { ...base, "main.js": "code v2" }));
    await w.run(5 * 60_000);
    assert.equal(w.folder.text("main.js"), "code v2");
    w.updater.close();
  });

  test("bytes that do not match their hash are never installed", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.site.corruptFiles = true;
    const v2 = release("second", { ...base, "main.js": "code v2" });
    w.site.publish(v2);
    await w.run(10 * 60_000);
    assert.equal(w.folder.text("main.js"), "code v1");
    assert.equal(installedVersion(w.folder), v1.release.version);
    assert.ok(String(w.plugin.last("failed")?.message).includes("did not match its hash"));
    // Fixed on the server: the next check installs it.
    w.site.corruptFiles = false;
    await w.run(TIMING.interval);
    assert.equal(w.folder.text("main.js"), "code v2");
    w.updater.close();
  });

  test("charts that do not compile change nothing", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.site.publish(release("broken chart", { ...base, "publication.scxml": "<scxml>not a chart" }));
    await w.run(60_000);
    assert.ok(String(w.plugin.last("failed")?.message).includes("charts do not load"));
    assert.equal(installedVersion(w.folder), v1.release.version);
    assert.equal(w.folder.text("publication.scxml"), PUBLICATION);
    w.updater.close();
  });

  test("a code release whose charts do not compile is never installed either", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.site.publish(release("new code, broken chart", { ...base, "main.js": "code v2", "publication.scxml": "<scxml>not a chart" }));
    await w.run(5 * 60_000);
    assert.ok(String(w.plugin.last("failed")?.message).includes("charts do not load"), JSON.stringify(w.plugin.reports.at(-1)));
    assert.equal(w.plugin.last("updated"), undefined, "never said updated");
    assert.equal(installedVersion(w.folder), v1.release.version);
    assert.equal(w.folder.text("main.js"), "code v1");
    assert.equal(w.plugin.reloads, 0);
    w.updater.close();
  });

  test("three releases are kept: the installed one and the two newest others", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    const versions = [v1.release.version];
    for (const n of [2, 3, 4]) {
      const next = release(`release ${n}`, { ...base, "main.js": `code v${n}` });
      versions.push(next.release.version);
      w.site.publish(next);
      await w.run(TIMING.interval);
      await w.restart();
    }
    assert.deepEqual(await w.folder.list("versions"), versions.slice(1).sort());
    w.updater.close();
  });
});

describe("going back", () => {
  test("switching to a kept version, which then stays until something newer comes", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    const v2 = release("broken", { ...base, "main.js": "code v2 (broken)" });
    w.site.publish(v2);
    await w.run(60_000);
    await w.restart();
    assert.equal(w.folder.text("main.js"), "code v2 (broken)");

    // Back to v1, from the settings or the command palette.
    const downloads = w.site.downloads.length;
    w.updater.switchTo(v1.release.version);
    await w.run(60_000);
    assert.equal(w.folder.text("main.js"), "code v1");
    assert.equal(w.site.downloads.length, downloads); // all of it was kept
    assert.equal(w.plugin.settings.skip, v2.release.version);
    await w.restart();

    // The server still has v2: the updater leaves it alone.
    await w.run(TIMING.interval);
    assert.equal(w.folder.text("main.js"), "code v1");
    assert.equal(w.plugin.last("skipping")?.version, v2.release.version);

    // Unless asked to.
    w.updater.check(true);
    await w.run(60_000);
    assert.equal(w.folder.text("main.js"), "code v2 (broken)");
    w.updater.switchTo(v1.release.version);
    await w.run(60_000);
    await w.restart();

    // A fix is deployed: that one is installed, and the skip is gone.
    const v3 = release("fixed", { ...base, "main.js": "code v3" });
    w.site.publish(v3);
    await w.run(TIMING.interval);
    assert.equal(w.folder.text("main.js"), "code v3");
    assert.equal(w.plugin.settings.skip, null);
    w.updater.close();
  });

  test("a version that is not kept here is reported, and nothing changes", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.updater.switchTo("000000000000");
    await w.run(60_000);
    assert.ok(String(w.plugin.last("failed")?.message).includes("not kept"));
    assert.equal(installedVersion(w.folder), v1.release.version);
    w.updater.close();
  });

  test("turning automatic updates off: no checks until asked", async () => {
    const v1 = release("first", base);
    const w = await world(v1);
    w.updater.setAuto(false);
    w.site.publish(release("second", { ...base, "main.js": "code v2" }));
    await w.run(2 * TIMING.interval);
    assert.equal(w.folder.text("main.js"), "code v1");
    w.updater.check();
    await w.run(60_000);
    assert.equal(w.folder.text("main.js"), "code v2");
    w.updater.close();
  });
});
