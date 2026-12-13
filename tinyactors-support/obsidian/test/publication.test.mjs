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
// the answer is lost), a status number, "late" (answered when the test
// releases it), or {after: ms} (answered that long after it was sent, on
// the test's clock: releaseDue)). An image is a slot (POST, answering the
// bytes the server holds) and its pieces (PUT ...&offset=N), as the server
// takes them (lib/gateway.mjs).
function standIn({ script = [], builds = 2, buildFails = false, waiting = null } = {}) {
  const server = { images: new Map(), pieces: new Map(), sizes: {}, draft: null, revision: null, state: "draft", published: null, polls: 0, log: [], buildFails, waiting };
  const pending = [];
  const slow = []; // [due, answer]
  let clock = null;
  const answer = (method, path, options) => {
    const [where, search] = path.split("?");
    const query = new URLSearchParams(search || "");
    const name = decodeURIComponent(where.split("/").pop());
    server.log.push(`${method} ${where}${query.has("offset") ? `@${query.get("offset")}` : ""}`);
    if (method === "POST" && where.includes("/images/")) {
      server.sizes[name] = JSON.parse(options.body).size;
      return { status: 200, body: { answer: "upload.opened", uploadURL: `https://support.test${where}?signature=s`, received: server.pieces.get(name)?.length ?? 0 } };
    }
    if (method === "PUT" && where.includes("/images/")) {
      const held = server.pieces.get(name) ?? new Uint8Array(0);
      const offset = Number(query.get("offset"));
      const piece = new Uint8Array(options.body);
      if (offset > held.length) return { status: 409, body: { received: held.length } };
      const end = offset + piece.length;
      const bytes = end > held.length ? new Uint8Array([...held.subarray(0, offset), ...piece]) : held;
      server.pieces.set(name, bytes);
      if (end < server.sizes[name]) return { status: 200, body: { answer: "upload.received", received: bytes.length } };
      server.images.set(name, bytes);
      return { status: 200, body: { answer: "image.saved", name } };
    }
    if (method === "PUT") {
      server.draft = options.body;
      server.revision = `r${server.draft.length}`;
      const problems = /BAD/.test(server.draft) ? [{ line: 7, message: "a heading of more than 8 words" }] : [];
      // the post as the server shows it: a failed build's failure stays on it until the next build
      const failure = server.state === "failed" ? { stage: "build", problems: [{ line: 3, message: "a sentence of 31 words" }] } : null;
      return { status: 200, body: { revision: server.revision, problems, preview: {}, state: server.state, failure } };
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
        server.state = server.buildFails ? "failed" : "published";
        if (!server.buildFails) server.published = server.revision;
      }
      return { status: 200, body: { slug: "x", state: server.state, revision: server.revision, publishedRevision: server.published,
                                    problems: server.state === "failed" ? [{ line: 3, message: "a sentence of 31 words" }] : [],
                                    waiting: server.state === "publishing" ? server.waiting : null } };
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
      if (fate.after) return new Promise((resolve) => slow.push([clock.now + fate.after, () => resolve(answer(method, path, options))]));
      return answer(method, path, options);
    }
  });
  return {
    server, api,
    releaseLate: () => pending.splice(0).forEach((f) => f()),
    // the test's clock, for the answers that take a while: releaseDue answers those due
    set clock(c) { clock = c; },
    releaseDue: () => { for (const entry of slow.filter(([due]) => due <= clock.now)) { slow.splice(slow.indexOf(entry), 1); entry[1](); } }
  };
}

async function start(network, timeouts = {}, { onProgress } = {}) {
  const clock = new tinyactors.SimulatedClock();
  network.clock = clock;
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
// Images of one piece each.
const small = () => prepared(undefined, [1024, 1024]);
// An image's bytes: a few, whatever its size says (the size is the label's),
// or with `sized`, as many as it says. The test drives its clock as fast as
// the host and the promises run, faster than a hash of megabytes.
const bytesOf = (image, size) => new Uint8Array(size).map((_, i) => (i * 7 + image.name.length) & 255);
const readBinary = async (image) => bytesOf(image, 16);
const sized = async (image) => bytesOf(image, image.size);

// Moves the clock a second at a time, letting the host, the promises and
// the hashing of the images' bytes (off the main thread: a timer, not an
// immediate, waits for it) run, until `done` settles.
async function run(clock, host, promise, { limit = 3 * 24 * 3600 } = {}) {
  let settled = false, value, error;
  promise.then((v) => { settled = true; value = v; }, (e) => { settled = true; error = e; });
  for (let i = 0; i < limit && !settled; i++) {
    await host.idle();
    await new Promise((resolve) => setTimeout(resolve, 0));
    if (settled) break;
    clock.increment(1000);
  }
  if (error) throw error;
  assert.ok(settled, "the publication ended");
  return value;
}

// Lets the host, the promises and the hashing of the images' bytes (off
// the main thread) run, with the clock where it is.
async function settle(host) {
  for (let k = 0; k < 10; k++) { await host.idle(); await new Promise((r) => setTimeout(r, 1)); }
}

// Moves the clock a second at a time, answering what is due on the way.
async function tick(net, clock, host, seconds) {
  for (let i = 0; i < seconds; i++) {
    await new Promise((r) => setTimeout(r, 1)); // the hash of the image's bytes, off the main thread
    clock.increment(1000);
    net.releaseDue();
    for (let k = 0; k < 4; k++) { await host.idle(); await new Promise((r) => setImmediate(r)); }
  }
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
  assert.deepEqual(net.server.log.slice(0, 6), ["POST /api/news/x/images/a.png", "PUT /api/news/x/images/a.png@0",
    "POST /api/news/x/images/b.webp", "PUT /api/news/x/images/b.webp@0", "PUT /api/news/x", "POST /api/news/x/publish"],
    "each image's slot, then its bytes");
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
  // a.png's slot answers; its one piece times out, and its answer comes during the backoff.
  const net = standIn({ script: ["ok", "late"] });
  const { clock, progress, publications } = await start(net, { request: 5000 });
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary });
  await settle(publications.host);
  await tick(net, clock, publications.host, 6);
  assert.equal(progress.filter(([event]) => event === "waiting").length, 1, "the piece timed out");
  net.releaseLate();
  await settle(publications.host);
  assert.ok(progress.some(([event, data]) => event === "sending" && data.step === "images" && data.index === 1),
    "on to the next image without waiting out the backoff");
  assert.equal(clock.now, 6000);
  const done = await run(clock, publications.host, outcome);
  assert.equal(done.outcome, "published");
  assert.equal(net.server.images.size, 2);
  assert.equal(net.server.log.filter((line) => line === "POST /api/news/x/images/a.png").length, 1, "a.png was not sent again");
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
  assert.ok(!net.server.log.includes("POST /api/news/x/publish"), "never published");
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

test("after a failed build, publishing again is not failed by that build's problems: they are not the note's", async () => {
  const net = standIn({ buildFails: true });
  const { clock, publications } = await start(net);
  const first = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary }));
  assert.equal(first.outcome, "failed", "the first build fails");
  net.server.buildFails = false;
  const again = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary }));
  assert.equal(again.outcome, "published", again.message);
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

// The server holds the publish and its build has not settled: the post
// says why it waits. The writer is told so, and a day of watching ends
// the watching here, not the publish: the post may still go live.
test("a build the website has not confirmed: the writer is told why it waits; a day of it stops watching, not failed", async () => {
  const waiting = { message: "the site hasn't confirmed it yet", problem: { message: "the deploy failed: wrangler: 500" }, commit: "c1" };
  const net = standIn({ builds: Infinity, waiting });
  const { clock, progress, publications } = await start(net, { giveUp: 60 * 60 * 1000 });
  const done = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary }));
  assert.equal(done.outcome, "stopped-watching", JSON.stringify(done));
  assert.deepEqual(done.waiting, waiting);
  const told = progress.filter(([event, data]) => event === "building" && data.waiting);
  assert.ok(told.length > 0, "the progress carries why");
  assert.equal(require("../src/panel.js").localLabel({ event: "building", data: told[0][1] }),
    "waiting on the website: the deploy failed: wrangler: 500; the server keeps trying");
  publications.close();
});

test("a server that never answers: given up after a day; online cuts a wait short; cancel ends it", async () => {
  const net = standIn({ script: Array(1000).fill("fail") });
  const { clock, publications } = await start(net, { giveUp: 60 * 60 * 1000 });
  const done = await run(clock, publications.host, publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(), readBinary }));
  assert.equal(done.outcome, "failed");
  assert.match(done.message, /gave up after a day of trying: a.png \(1\/2\) never got through/);

  // the request online sends again reaches the server and its answer is lost: Stop comes at the first image
  const net2 = standIn({ script: ["fail", "lose"] });
  const second = await start(net2);
  const outcome = second.publications.publish({ key: "k", path: "k", slug: "y", prepared: prepared(), readBinary });
  await second.publications.host.idle();
  await new Promise((r) => setImmediate(r));
  await second.publications.host.idle();
  const before = net2.server.log.length;
  second.publications.online();
  await settle(second.publications.host);
  assert.ok(net2.server.log.length > before, "online sent the request again without waiting");
  second.publications.cancel("y");
  assert.equal((await run(second.clock, second.publications.host, outcome)).outcome, "cancelled");
  publications.close();
  second.publications.close();
});

test("Stop after the server took the publish ends only the watching here: the build goes on and may still go live", async () => {
  const net = standIn({ builds: 1000 });
  const { clock, publications } = await start(net);
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary });
  for (let i = 0; i < 120 && net.server.state !== "publishing"; i++) await tick(net, clock, publications.host, 1);
  assert.equal(net.server.state, "publishing", "the server took the publish (202)");
  publications.cancel("x");
  const done = await run(clock, publications.host, outcome);
  assert.equal(done.outcome, "stopped-watching", "not cancelled: the site may still change");
  assert.equal(done.revision, net.server.revision, "the revision that may still go live");
  publications.close();
});

test("Stop once the publish is sent, before its answer: the server may have taken it, so the post may still go live", async () => {
  // two images of one piece (a slot and a piece each), the draft, then the publish, whose answer is lost
  const net = standIn({ script: ["ok", "ok", "ok", "ok", "ok", "lose"], builds: 1000 });
  const { clock, publications } = await start(net);
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: small(), readBinary });
  for (let i = 0; i < 30 && net.server.state !== "publishing"; i++) await tick(net, clock, publications.host, 1);
  assert.equal(net.server.state, "publishing", "the server took the publish; the plugin never heard");
  publications.cancel("x");
  const done = await run(clock, publications.host, outcome);
  assert.equal(done.outcome, "stopped-watching", "not cancelled: the site may still change");
  assert.equal(done.revision, net.server.revision);
  publications.close();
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

const uploading = (progress, index) => progress.filter(([event, data]) => event === "uploading" && data.index === index).map(([, data]) => data);

test("each piece that goes through restarts the minute: 387 KB at 50 s a piece is never cut off", async () => {
  const net = standIn({ script: ["ok", ...Array(7).fill({ after: 50_000 })] });
  const { clock, progress, publications } = await start(net);
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(undefined, [387 * 1024, 1024]), readBinary: sized });
  await settle(publications.host);
  await tick(net, clock, publications.host, 7 * 50 + 5);
  assert.equal(progress.filter(([event]) => event === "waiting").length, 0, "six minutes for one image, and no timeout");
  assert.ok(net.server.images.has("a.png"));
  assert.deepEqual(uploading(progress, 0).map((data) => data.sent), [0, 1, 2, 3, 4, 5, 6].map((k) => k * 65536).concat([387 * 1024]),
    "the slot's answer and each piece's reported, with the bytes the server holds");
  assert.ok(uploading(progress, 0).every((data) => data.total === 387 * 1024 && data.name === "a.png" && data.count === 2));
  assert.equal((await run(clock, publications.host, outcome)).outcome, "published");
  publications.close();
});

test("a stall times out a minute after the last piece; the next attempt resumes from the bytes the server holds", async () => {
  // The slot, two pieces, then a third the server takes but whose answer is lost.
  const net = standIn({ script: ["ok", "ok", "ok", "lose"] });
  const { clock, progress, publications } = await start(net);
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(undefined, [387 * 1024, 1024]), readBinary: sized });
  await settle(publications.host);
  await tick(net, clock, publications.host, 59);
  const waiting = () => progress.filter(([event]) => event === "waiting");
  assert.equal(waiting().length, 0, "still waiting for the piece at 59 s");
  await tick(net, clock, publications.host, 1);
  assert.equal(waiting().length, 1, "given up a minute after the last piece went through");
  assert.equal(waiting()[0][1].seconds, 2, "the first attempt without progress");
  await tick(net, clock, publications.host, 2);
  await settle(publications.host);
  const images = net.server.log.filter((line) => line.includes("/images/a.png"));
  assert.deepEqual(images.slice(0, 6), ["POST /api/news/x/images/a.png", "PUT /api/news/x/images/a.png@0", "PUT /api/news/x/images/a.png@65536",
    "PUT /api/news/x/images/a.png@131072", "POST /api/news/x/images/a.png", "PUT /api/news/x/images/a.png@196608"],
    "the slot again, which says what the server holds, and on from there: no byte sent twice");
  assert.equal((await run(clock, publications.host, outcome)).outcome, "published");
  assert.deepEqual(net.server.images.get("a.png"), await sized({ name: "a.png", size: 387 * 1024 }), "the image whole, from its pieces");
  publications.close();
});

test("attempts count only failures without progress: a piece that goes through starts the backoff again", async () => {
  // The slot, a piece, a 502; three times.
  const net = standIn({ script: ["ok", "ok", 502, "ok", "ok", 502, "ok", "ok", 502] });
  const { clock, progress, publications } = await start(net);
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(undefined, [387 * 1024, 1024]), readBinary: sized });
  await settle(publications.host);
  await tick(net, clock, publications.host, 20);
  assert.deepEqual(progress.filter(([event]) => event === "waiting").map(([, data]) => data.seconds), [2, 2, 2]);
  assert.equal((await run(clock, publications.host, outcome)).outcome, "published");
  publications.close();
});

test("a piece of a timed-out attempt that goes through after all cuts the backoff short", async () => {
  // The slot, then a piece answered after 60.5 s: past its minute, during the backoff.
  const net = standIn({ script: ["ok", { after: 60_500 }] });
  const { clock, progress, publications } = await start(net);
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: prepared(undefined, [387 * 1024, 1024]), readBinary: sized });
  await settle(publications.host);
  await tick(net, clock, publications.host, 60);
  assert.equal(progress.filter(([event]) => event === "waiting").length, 1);
  await tick(net, clock, publications.host, 1);
  assert.equal(clock.now, 61_000);
  assert.equal(progress.filter(([event, data]) => event === "sending" && data.index === 0).length, 2,
    "sent again as soon as the link moved, before the 2 s backoff ended");
  assert.equal((await run(clock, publications.host, outcome)).outcome, "published");
  publications.close();
});

test("a late answer to an earlier step is not the answer to the request in flight", async () => {
  // The draft's first attempt is answered 90 s later, after its timeout;
  // the second goes through, and the publish is lost on the way. The late
  // 200 to the draft arrives while the publish is in flight: it says
  // nothing about the publish, so the publication must not end there.
  const net = standIn({ script: [{ after: 90_000 }, "ok", "drop"] });
  const { clock, publications } = await start(net);
  let ended = null;
  const outcome = publications.publish({ key: "k", path: "k", slug: "x", prepared: { markdown: "---\ntitle: x\n---\n\nHello\n", images: [] }, readBinary });
  outcome.then((done) => { ended = done; });
  await settle(publications.host);
  await tick(net, clock, publications.host, 95);
  await settle(publications.host);
  assert.deepEqual(net.server.log, ["PUT /api/news/x", "PUT /api/news/x"], "the draft twice; the publish lost on the way");
  assert.equal(ended, null, "not told published by the draft's late answer");
  const done = await run(clock, publications.host, outcome);
  assert.equal(done.outcome, "published");
  assert.equal(net.server.published, net.server.revision, "published because the server built it");
  assert.ok(net.server.log.includes("POST /api/news/x/publish"), "the publish was sent again, and reached the server");
  publications.close();
});
