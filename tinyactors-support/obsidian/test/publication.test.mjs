// The publication actor (charts/publication.scxml, run by
// src/publications.js) against a stand-in news API on a SimulatedClock:
// the happy path, retries with backoff, late answers, a refusal, the
// draft's problems, a build that fails, a day of no answers, cancelling.
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const { startPublications, tinyactors } = require("../src/publications.js");
const wasm = readFileSync(new URL("../node_modules/@tinyactors/wasm/tinyactors.wasm", import.meta.url));
const chart = readFileSync(new URL("../charts/publication.scxml", import.meta.url), "utf8");

// The news API as the server keeps it, with a network in front that the
// test breaks on purpose: `script` is a list of what happens to each
// request in turn ("ok", "drop" (no answer ever), "lose" (the server acted,
// the answer is lost), a status number, or "late" (answered after
// `lateBy` ms)).
function standIn({ script = [], builds = 2, buildFails = false } = {}) {
  const server = { images: new Map(), draft: null, revision: null, state: "draft", published: null, polls: 0, log: [] };
  const pending = [];
  const answer = (method, path, options) => {
    server.log.push(`${method} ${path}`);
    if (method === "PUT" && path.includes("/images/")) {
      server.images.set(decodeURIComponent(path.split("/").pop()), options.body);
      return { status: 200, body: { name: path.split("/").pop() } };
    }
    if (method === "PUT") {
      server.draft = options.body;
      server.revision = `r${server.draft.length}`;
      const problems = /BAD/.test(server.draft) ? [{ line: 7, message: "a heading of more than 8 words" }] : [];
      return { status: 200, body: { revision: server.revision, problems, preview: {} } };
    }
    if (method === "POST") {
      const { revision } = JSON.parse(options.body);
      if (revision !== server.revision) return { status: 409, body: { message: "not the draft's revision" } };
      if (server.published === revision) return { status: 200, body: { state: "published", revision } };
      server.state = "publishing";
      server.polls = 0;
      return { status: 202, body: { state: "publishing", revision } };
    }
    if (method === "GET") {
      if (server.state === "publishing" && ++server.polls >= builds) {
        server.state = buildFails ? "failed" : "published";
        if (!buildFails) server.published = server.revision;
      }
      return { status: 200, body: { slug: "x", state: server.state, revision: server.revision, publishedRevision: server.published,
                                    problems: server.state === "failed" ? [{ line: 3, message: "a sentence of 31 words" }] : [] } };
    }
    return { status: 404, body: null };
  };
  let n = 0;
  const api = () => ({
    news: (slug) => `/api/news/${slug}`,
    async send(method, path, options = {}) {
      const fate = script[n++] ?? "ok";
      if (fate === "drop") return new Promise(() => {});
      if (fate === "lose") { answer(method, path, options); return new Promise(() => {}); }
      if (fate === "fail") throw new Error("ECONNRESET");
      if (typeof fate === "number") return { status: fate, body: { message: `HTTP ${fate} from a proxy` } };
      if (fate === "late") return new Promise((resolve) => pending.push(() => resolve(answer(method, path, options))));
      if (fate === "late-502") return new Promise((resolve) => pending.push(() => resolve({ status: 502, body: { message: "HTTP 502 from a proxy" } })));
      return answer(method, path, options);
    }
  });
  return { server, api, releaseLate: () => pending.splice(0).forEach((f) => f()) };
}

async function start(network, timeouts = {}, { onProgress } = {}) {
  const clock = new tinyactors.SimulatedClock();
  const outbox = new Map();
  const progress = [];
  const publications = await startPublications({
    wasm, chart, clock, api: network.api, timeouts,
    outbox: { remember: async (e) => outbox.set(e.key, e), forget: async (k) => outbox.delete(k) },
    onProgress: (key, event, data) => {
      progress.push([event, data]);
      if (onProgress) onProgress(key, event, data);
    }
  });
  return { clock, outbox, progress, publications };
}

const prepared = (markdown = "---\ntitle: x\n---\n\nHello\n", sizes = [3565158, 2048]) => ({
  markdown,
  images: [{ name: "a.png", contentType: "image/png", size: sizes[0] }, { name: "b.webp", contentType: "image/webp", size: sizes[1] }]
});
// Images small enough that their requests time out as any other does.
const small = () => prepared(undefined, [1024, 1024]);
const readBinary = async (image) => new TextEncoder().encode(`bytes of ${image.name}`);

// Moves the clock a second at a time, letting the host and the promises run, until `done` settles.
async function run(clock, host, promise, { limit = 3 * 24 * 3600 } = {}) {
  let settled = false, value, error;
  promise.then((v) => { settled = true; value = v; }, (e) => { settled = true; error = e; });
  for (let i = 0; i < limit && !settled; i++) {
    await host.idle();
    await new Promise((resolve) => setImmediate(resolve));
    if (settled) break;
    clock.increment(1000);
  }
  if (error) throw error;
  assert.ok(settled, "the publication ended");
  return value;
}

test("images, then the draft, then the publish, then the build: published", async () => {
  const net = standIn();
  const { clock, outbox, progress, publications } = await start(net);
  const outcome = publications.publish({ key: "News/X.md", path: "News/X.md", slug: "x", prepared: prepared(), readBinary });
  await new Promise((r) => setImmediate(r));
  assert.ok(outbox.has("News/X.md"), "written down before anything is sent");
  const done = await run(clock, publications.host, outcome);
  assert.equal(done.outcome, "published");
  assert.equal(done.revision, net.server.revision);
  assert.deepEqual([...net.server.images.keys()], ["a.png", "b.webp"]);
  assert.deepEqual(net.server.log.slice(0, 4), ["PUT /api/news/x/images/a.png", "PUT /api/news/x/images/b.webp", "PUT /api/news/x", "POST /api/news/x/publish"]);
  assert.ok(progress.some(([event]) => event === "building"), "the build is reported while it runs");
  assert.equal(outbox.size, 0, "forgotten once it ended");
  publications.close();
});

test("no answer, a lost answer, a 502 and a dropped connection: waited out, sent again, published", async () => {
  const net = standIn({ script: ["drop", "ok", "lose", 502, "fail", "ok"] });
  const { clock, progress, publications } = await start(net, { request: 10_000 });
  const done = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  assert.equal(done.outcome, "published");
  const waits = progress.filter(([event]) => event === "waiting").map(([, d]) => d.seconds);
  assert.deepEqual(waits.slice(0, 3), [2, 2, 4], "the backoff doubles for one step, and starts again for the next");
  publications.close();
});

test("an answer that comes after its timeout and says yes moves on at once", async () => {
  const net = standIn({ script: ["late"] });
  const { clock, publications } = await start(net, { request: 5000 });
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary });
  for (let i = 0; i < 8; i++) { await publications.host.idle(); clock.increment(1000); }
  net.releaseLate();
  const done = await run(clock, publications.host, outcome);
  assert.equal(done.outcome, "published");
  assert.equal(net.server.images.size, 2);
  publications.close();
});

test("a 403 stops at once, with the server's message", async () => {
  const net = standIn({ script: [403] });
  const { clock, publications } = await start(net);
  const done = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  assert.equal(done.outcome, "failed");
  assert.equal(done.status, 403);
  assert.match(done.message, /HTTP 403 from a proxy/);
  publications.close();
});

test("a draft the server finds problems in is not published, and says them by line", async () => {
  const net = standIn();
  const { clock, publications } = await start(net);
  const done = await run(clock, publications.host,
    publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared("---\ntitle: x\n---\n\nBAD\n"), readBinary }));
  assert.equal(done.outcome, "failed");
  assert.deepEqual(done.problems, ["line 7: a heading of more than 8 words"]);
  assert.ok(!net.server.log.some((line) => line.startsWith("POST")), "never published");
  publications.close();
});

test("a build that fails is the publication's failure, with the build's problems", async () => {
  const net = standIn({ buildFails: true });
  const { clock, publications } = await start(net);
  const done = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  assert.equal(done.outcome, "failed");
  assert.deepEqual(done.problems, ["line 3: a sentence of 31 words"]);
  publications.close();
});

test("a revision live already answers published without a build", async () => {
  const net = standIn();
  const { clock, publications } = await start(net);
  const first = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  const polls = net.server.log.filter((l) => l.startsWith("GET")).length;
  const again = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  assert.equal(first.outcome, "published");
  assert.equal(again.outcome, "published");
  assert.equal(net.server.log.filter((l) => l.startsWith("GET")).length, polls, "no build watched the second time");
  publications.close();
});

test("a server that never answers: given up after a day; online cuts a wait short; cancel ends it", async () => {
  const net = standIn({ script: Array(1000).fill("fail") });
  const { clock, publications } = await start(net, { giveUp: 60 * 60 * 1000 });
  const done = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  assert.equal(done.outcome, "failed");
  assert.match(done.message, /gave up after a day of trying: a.png \(1\/2\) never got through/);

  const net2 = standIn({ script: ["fail"] });
  const second = await start(net2);
  const outcome = second.publications.publish({ key: "k", path: "k", slug: "y", prepared: prepared(), readBinary });
  await second.publications.host.idle();
  await new Promise((r) => setImmediate(r));
  await second.publications.host.idle();
  const before = net2.server.log.length;
  second.publications.online();
  await second.publications.host.idle();
  await new Promise((r) => setImmediate(r));
  assert.ok(net2.server.log.length > before, "online sent the request again without waiting");
  second.publications.cancel("y");
  assert.equal((await run(second.clock, second.publications.host, outcome)).outcome, "cancelled");
  publications.close();
  second.publications.close();
});

test("each image's progress names it, its place and its size, for the panel's label", async () => {
  const { localLabel } = require("../src/panel.js");
  const net = standIn();
  const { clock, progress, publications } = await start(net);
  await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  const labels = progress.filter(([event, data]) => event === "sending" && data.step === "images").map(([event, data]) => localLabel({ event, data }));
  assert.deepEqual(labels, ["uploading a.png (1/2, 3.4 MB)", "uploading b.webp (2/2, 2 KB)"]);
  publications.close();
});

test("a progress handler that throws does not disturb the publication", async () => {
  const net = standIn();
  const { clock, progress, publications } = await start(net, {}, { onProgress: () => { throw new Error("the panel is gone"); } });
  const error = console.error;
  console.error = () => {};
  try {
    const done = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }), { limit: 600 });
    assert.equal(done.outcome, "published");
  } finally {
    console.error = error;
  }
  assert.ok(!progress.some(([event]) => event === "waiting"), "no attempt was taken for failed");
  publications.close();
});

test("a late failure for an earlier attempt is dropped: only the request in flight can fail", async () => {
  // The first PUT times out; its 502 arrives while the second is in flight.
  const net = standIn({ script: ["late-502", "drop"] });
  const { clock, progress, publications } = await start(net, { request: 5000 });
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary });
  for (let i = 0; i < 9; i++) { await publications.host.idle(); clock.increment(1000); }
  const waiting = () => progress.filter(([event]) => event === "waiting").length;
  assert.equal(waiting(), 1, "the first attempt timed out");
  assert.equal(progress.filter(([event]) => event === "sending").length, 2, "the second is in flight");
  net.releaseLate();
  for (let i = 0; i < 3; i++) { await publications.host.idle(); await new Promise((r) => setImmediate(r)); }
  assert.equal(waiting(), 1, "the earlier attempt's 502 changed nothing");
  publications.cancel("x");
  assert.equal((await run(clock, publications.host, outcome)).outcome, "cancelled");
  publications.close();
});

test("an image's request may take as long as its bytes take at 2 KB/s, over the minute; other requests a minute", async () => {
  // 387 KB on a plane's uplink: 60 s + 396,288 B / 2,048 B/s = 253.5 s.
  const net = standIn({ script: ["late", "drop", "ok", "drop"] });
  const { clock, progress, publications } = await start(net);
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(undefined, [387 * 1024, 1024]), readBinary });
  const sending = () => progress.filter(([event]) => event === "sending");
  const waiting = () => progress.filter(([event]) => event === "waiting");
  const tick = async (seconds) => {
    for (let i = 0; i < seconds; i++) { await publications.host.idle(); await new Promise((r) => setImmediate(r)); clock.increment(1000); }
    await publications.host.idle();
    await new Promise((r) => setImmediate(r));
  };
  await tick(253);
  assert.equal(waiting().length, 0, "still uploading after 253 s: not abandoned at a minute");
  await tick(1);
  assert.equal(waiting().length, 1, "given up at 253.5 s, and sent again after the backoff");
  await tick(3);
  assert.equal(sending().length, 2, "the second attempt is in flight");
  assert.equal(sending()[1][1].index, 0);

  // The first attempt's answer comes after all, and it worked: on to the next image.
  net.releaseLate();
  await tick(0);
  assert.equal(sending().length, 3);
  assert.equal(sending()[2][1].index, 1, "a late success of an earlier attempt moves on");
  assert.ok(net.server.images.has("a.png"));

  // b.webp (1 KB) went through; the draft's request gets a minute, no more.
  await tick(0);
  const draft = sending().findIndex(([, data]) => data.step === "draft");
  assert.ok(draft > 0, "the draft is in flight");
  await tick(59);
  assert.equal(waiting().length, 1, "the draft's request waits its minute");
  await tick(1);
  assert.equal(waiting().length, 2, "and no more");
  publications.cancel("x");
  assert.equal((await run(clock, publications.host, outcome)).outcome, "cancelled");
  publications.close();
});

test("an image of a size nobody knows is given the time of the largest the site takes", async () => {
  const net = standIn({ script: ["drop"] });
  const { clock, progress, publications } = await start(net, { request: 1000 });
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(undefined, [null, 1024]), readBinary });
  // 1 s + 5 MB / 2 KB/s = 2561 s.
  for (let i = 0; i < 2560; i++) { await publications.host.idle(); clock.increment(1000); }
  await publications.host.idle();
  assert.equal(progress.filter(([event]) => event === "waiting").length, 0, "not given up before 2561 s");
  clock.increment(1000);
  await publications.host.idle();
  assert.equal(progress.filter(([event]) => event === "waiting").length, 1);
  publications.cancel("x");
  assert.equal((await run(clock, publications.host, outcome)).outcome, "cancelled");
  publications.close();
});
