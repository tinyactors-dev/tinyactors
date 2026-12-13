"use strict";

// The plugin's updater: charts/updater.scxml, and the three I/O processors it
// talks to the world through -- the server (https://mcp.tinyactors.dev/obsidian/,
// its latest.json and files/<sha256>), the plugin's own folder, and the
// plugin -- each a thin adapter over what is passed in here, so that the
// Obsidian wiring (main.js) and the tests (test/updater.test.mjs) give it the
// real thing or a stand-in. Copied from dariohamidi.com's plugin, whose
// updater this is.
//
// The plugin's folder, as the updater keeps it:
//
//   main.js, tinyactors.wasm, *.scxml, ..., release.json    the installed release
//   versions/<version>/...                                  every release kept, the
//                                                           installed one included
//
// Plugin sync carries the whole folder to the other devices.

const { tinyactors, deferred, compile } = require("./actors.js");
const { Host } = tinyactors;

const VERSIONS = "versions";

async function sha256(bytes) {
  const digest = await crypto.subtle.digest("SHA-256", bytes);
  return Array.from(new Uint8Array(digest), (b) => b.toString(16).padStart(2, "0")).join("");
}

const text = (bytes) => new TextDecoder().decode(bytes);
const bytesOf = (value) => (typeof value === "string" ? new TextEncoder().encode(value) : value);

/**
 * The plugin's folder, over `folder`'s primitives, paths relative to it:
 *   read(path) -> Uint8Array | null     write(path, bytes)
 *   list(dir) -> names                  remove(dir)    (recursively)
 */
function store(folder, site) {
  const readRelease = async (dir) => {
    const bytes = await folder.read(`${dir}/release.json`);
    return bytes ? JSON.parse(text(bytes)) : null;
  };
  const kept = async () => {
    const names = await folder.list(VERSIONS).catch(() => []);
    const releases = [];
    for (const name of names) {
      const release = await readRelease(`${VERSIONS}/${name}`).catch(() => null);
      if (release && release.version === name) releases.push(release);
    }
    return releases;
  };

  return {
    readRelease,
    kept,

    /** The file at its place in versions/<version>/, with the hash it should have. */
    async stage(version, name, expected) {
      const path = `${VERSIONS}/${version}/${name}`;
      const there = await folder.read(path);
      if (there && (await sha256(there)) === expected) return "staged";
      // The same file in another kept release, or the installed one: no download.
      for (const dir of [".", ...(await kept()).map((r) => `${VERSIONS}/${r.version}`)]) {
        const release = await readRelease(dir).catch(() => null);
        const file = release && release.files && release.files[name];
        if (!file || file.sha256 !== expected) continue;
        const bytes = await folder.read(`${dir}/${name}`);
        if (bytes && (await sha256(bytes)) === expected) {
          await folder.write(path, bytes);
          return "staged";
        }
      }
      const bytes = await site.file(expected); // throws when there is no answer
      if ((await sha256(bytes)) !== expected) return "corrupt";
      await folder.write(path, bytes);
      return "staged";
    },

    /** The staged release becomes the installed one: main.js and release.json last. */
    async install(release) {
      const dir = `${VERSIONS}/${release.version}`;
      await folder.write(`${dir}/release.json`, bytesOf(JSON.stringify(release, null, 2) + "\n"));
      const names = Object.keys(release.files).sort((a, b) => (a === "main.js") - (b === "main.js"));
      for (const name of names) {
        const bytes = await folder.read(`${dir}/${name}`);
        if (!bytes) throw new Error(`${name} is missing from ${dir}`);
        await folder.write(name, bytes);
      }
      await folder.write("release.json", bytesOf(JSON.stringify(release, null, 2) + "\n"));
    },

    /** Keeps the installed release and the newest others, `keep` in all. */
    async prune(current, keep) {
      const releases = (await kept()).sort((a, b) => String(b.date).localeCompare(String(a.date)));
      const keeping = new Set([current, ...releases.filter((r) => r.version !== current).slice(0, keep - 1).map((r) => r.version)]);
      for (const name of await folder.list(VERSIONS).catch(() => [])) if (!keeping.has(name)) await folder.remove(`${VERSIONS}/${name}`);
    },

    /**
     * The installed release, kept under versions/ too, so that it can be gone
     * back to once something newer is installed.
     */
    async adopt() {
      const release = await readRelease(".");
      if (!release) return null;
      const dir = `${VERSIONS}/${release.version}`;
      if (!(await folder.read(`${dir}/release.json`))) {
        for (const name of Object.keys(release.files)) {
          const bytes = await folder.read(name);
          if (bytes) await folder.write(`${dir}/${name}`, bytes);
        }
        await folder.write(`${dir}/release.json`, bytesOf(JSON.stringify(release, null, 2) + "\n"));
      }
      return release;
    }
  };
}

/**
 * Starts the updater.
 *
 *   chart     the text of charts/updater.scxml (tinyactors is already loaded)
 *   folder    the plugin folder's primitives (see store above)
 *   site      the server: { latest() -> release, file(sha256) -> bytes }; reject for no answer
 *   plugin    { quiet() -> boolean, loadCharts(charts: {name: text}), reload(),
 *               remember({ skip }), report(data) }
 *   settings  { skip, auto }
 *   server    the server's host, for the messages
 *   clock, timing   for tests: a SimulatedClock, and { firstCheck, interval, requestTimeout }
 */
async function startUpdater({ chart, folder, site, plugin, settings = {}, server, clock, timing = {} }) {
  const files = store(folder, site);
  const installed = (await files.adopt()) || { version: "", files: {} };

  // The releases the actor has been told about, by version: install and
  // load-charts use exactly the manifest the chart decided from.
  const pending = new Map();
  const remember = (release) => {
    pending.set(release.version, release);
    return release;
  };

  const compiled = compile("updater.scxml", chart);
  let host;
  host = new Host(compiled, {
    system: "update",
    ...(clock ? { clock } : {}),
    ioProcessors: {
      site: deferred(() => host, async () => ["release", { release: remember(await site.latest()) }]),
      store: deferred(() => host, async ({ event, data }) => {
        if (event === "stage") return [await files.stage(data.version, data.name, data.sha256), {}];
        if (event === "release") {
          const release = await files.readRelease(`${VERSIONS}/${data.version}`);
          if (!release) throw new Error("not kept");
          return ["release", { release: remember(release) }];
        }
        if (event === "install") {
          // The release as staged: kept or downloaded, its manifest is the one
          // the chart decided on.
          await files.install(pending.get(data.version));
          return ["installed", {}];
        }
        if (event === "prune") {
          await files.prune(data.current, data.keep);
          return null;
        }
        throw new Error(`store: no ${event}`);
      }),
      plugin: deferred(() => host, async ({ event, data }) => {
        if (event === "quiet") return [plugin.quiet() ? "quiet" : "busy", {}];
        if (event === "load-charts") {
          const release = pending.get(data.version);
          const charts = {};
          for (const name of Object.keys(release.files).filter((n) => n.endsWith(".scxml")))
            charts[name] = text(await folder.read(`${VERSIONS}/${data.version}/${name}`));
          try {
            if (data.check) for (const [name, chart] of Object.entries(charts)) compile(name, chart).close();
            else await plugin.loadCharts(charts);
          } catch (error) {
            return ["charts-refused", { message: String((error && error.message) || error) }];
          }
          return ["charts-loaded", {}];
        }
        if (event === "reload") return void plugin.reload();
        if (event === "remember") return void (await plugin.remember({ skip: data.skip ?? null }));
        if (event === "report") return void plugin.report({ ...data });
        throw new Error(`plugin: no ${event}`);
      })
    }
  });
  compiled.close();

  const params = { current: installed.version, installed: installed.files, skip: settings.skip ?? null, auto: settings.auto !== false };
  if (server) params.server = server;
  for (const key of ["firstCheck", "interval", "requestTimeout"]) if (timing[key] !== undefined) params[key] = timing[key];
  const actor = host.spawn("updater", { name: "updater", params });

  return {
    host,
    actor,
    installed,
    store: files,
    /** Look now; with force, install the newest even if it is the one gone back from. */
    check(force = false) {
      actor.send("check", { force });
    },
    /** Install a kept version (going back, or forward again). */
    switchTo(version) {
      actor.send("switch", { version });
    },
    setAuto(auto) {
      actor.send("set-auto", { auto });
    },
    kept: () => files.kept(),
    close() {
      host.close();
    }
  };
}

module.exports = { startUpdater, sha256 };
