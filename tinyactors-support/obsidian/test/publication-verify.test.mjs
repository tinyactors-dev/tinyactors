// The publication actor (charts/publication.scxml, run by
// src/publications.js in its own host) searched by Verify against the
// world in test/world/: tinyactors-support's news charts behind the
// gateway of Verify's Obsidian world, and a network link whose weather
// Verify's chooser picks per episode and per request (drops, lost answers,
// late answers, refusals, duplicates, reordering). Each episode is one
// seed: a publication of one post, from pressing Publish to its outcome,
// and the promise the writer is given (told published, the site serves
// that revision) held by the world's live-at-revision monitor.
import { test } from "node:test";
import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { search } from "../../../tinyactors-verify/src/library.mjs";
import { revision } from "../../lib/news/post.mjs";

const require = createRequire(import.meta.url);
const { startPublications, tinyactors } = require("../src/publications.js");
const wasm = readFileSync(new URL("../node_modules/@tinyactors/wasm/tinyactors.wasm", import.meta.url));
// PUBLICATION_CHART: another version of the chart to search (a regression check)
const chart = readFileSync(process.env.PUBLICATION_CHART ?? new URL("../charts/publication.scxml", import.meta.url), "utf8");
const world = new URL("./world/", import.meta.url).pathname;
// Findings kept from earlier searches, each { seed, journal } with what it
// found (late-answer.json: a draft's late 200 read as the publish's answer,
// fixed in dce353664), replayed before the search: a bug found once stays
// found in one cheap episode. The search itself is random, and a bug that
// needs a few faults in a row takes many episodes: VERIFY_EPISODES (the full
// pass gives 200) widens it.
const findings = new URL("./world/findings/", import.meta.url);
const kept = readdirSync(findings).filter((f) => f.endsWith(".json")).sort().map((f) => JSON.parse(readFileSync(new URL(f, findings), "utf8")));
const episodes = Number(process.env.VERIFY_EPISODES ?? 10);

const slug = "hibernating-carts";
const markdown = "---\ntitle: Shopping carts that sleep\ndescription: \"A cart actor per visitor, hibernated when idle.\"\n---\n\nMost carts sit idle.\n\n## One actor per cart\n\nEach cart is an actor.\n";

// The plugin's news API client (src/core.js's `send(method, path,
// options)`) over the world's link: each request is the event the gateway
// takes, its answer the response; a refused request is a network error.
const network = (request) => () => ({
  news: (s) => `/api/news/${s}`,
  async send(method, path, options = {}) {
    const [, , , s, what] = path.split("?")[0].split("/");
    const at = { slug: decodeURIComponent(s) };
    const [event, data] =
      method === "PUT" ? ["put.draft", { ...at, markdown: String(options.body) }]
      : method === "POST" && what === "publish" ? ["post.publish", { ...at, ...JSON.parse(options.body) }]
      : method === "GET" ? ["get.state", at]
      : [null, null];
    if (!event) throw new Error(`no request for ${method} ${path}`);
    try {
      const { data: answer } = await request("http", event, data);
      return { status: answer.status, body: answer.body };
    } catch {
      throw new Error("ECONNRESET");
    }
  }
});

// One episode's writer: three revisions of the post, each published a few
// seconds after the last one ended (the first after the network's first
// weather), each press and outcome told to the monitor as the Obsidian
// world's writer tells them.
async function publication({ request, observe }) {
  const clock = new tinyactors.SimulatedClock();
  const publications = await startPublications({
    wasm, chart, clock, api: network(request),
    outbox: { remember: async () => {}, forget: async () => {} }
  });
  const timers = []; // [due, resolve]
  const later = (ms) => new Promise((resolve) => timers.push([clock.now + ms, resolve]));
  const done = (async () => {
    for (let n = 1; n <= 3; n++) {
      await later(6000);
      const text = `${markdown}\nRevision ${n}.\n`;
      const pressed = revision(text, {});
      await observe({ kind: "pressed", key: slug, device: "writer", revision: pressed, images: {} });
      const ended = await publications.publish({ key: "News/x.md", path: "News/x.md", slug, prepared: { markdown: text, images: [] }, readBinary: async () => new Uint8Array(0) });
      await observe({ kind: "outcome", key: slug, device: "writer", outcome: ended.outcome, revision: pressed, status: ended.status ?? null, message: ended.message ?? null });
    }
  })();
  return {
    done,
    async tick(ms) {
      clock.increment(ms);
      for (const timer of timers.filter(([due]) => due <= clock.now)) { timers.splice(timers.indexOf(timer), 1); timer[1](); }
      for (let k = 0; k < 4; k++) { await publications.host.idle(); await new Promise((resolve) => setImmediate(resolve)); }
    },
    close: () => publications.close()
  };
}

test("told published, the post is live at that revision: whatever the network does to each request", async () => {
  const result = await search(world, { seed: 1, episodes, replay: kept, horizon: 30 * 60_000, calm: 1, application: publication });
  assert.equal(result.episodes, kept.length + episodes);
  assert.deepEqual(result.findings.map(({ seed, promise, key, message }) => ({ seed, promise, key, message })), []);
});
