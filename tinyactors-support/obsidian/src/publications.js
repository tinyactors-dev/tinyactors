"use strict";

// Publications on their way: one actor per news note, running
// charts/publication.scxml on @tinyactors/wasm's "ecmascript" datamodel
// (QuickJS).
//
// The chart decides what happens next (send, wait, retry, watch the build,
// give up); this file does what a chart cannot -- the requests, the
// progress messages, remembering what was in flight -- and nothing else.
// It has no Obsidian in it: the plugin hands it the news API's client
// (src/core.js, over Obsidian's HTTP request and the login actor's token), the bytes of
// the WebAssembly module and the chart's text; test/ hands it a simulated
// network and a SimulatedClock.

const { tinyactors, deferred, find, compile } = require("./actors.js");
const { uploadImage } = require("./core.js");
const { init, Host } = tinyactors;

const CHART = "publication";
const nameOf = (slug) => `${CHART}.${slug}`;

/**
 * Starts the host.
 *
 *   wasm        the module's bytes (tinyactors.wasm), or anything init() takes
 *   chart       the text of charts/publication.scxml
 *   api         () => the news API's client (core.client): its `send`
 *   outbox      { remember(entry), forget(key) }: where the publications in
 *               flight are written down, so a publish survives a restart
 *   onProgress  (key, event, data) for the user
 *   clock       a SimulatedClock, in tests
 *   timeouts    { request, giveUp, watchFirst, watchMost } in ms, over the chart's
 */
async function startPublications({ wasm, chart, api, outbox, onProgress = () => {}, clock, timeouts = {}, hostOptions = {} }) {
  await init(wasm);
  const compiled = compile("publication.scxml", chart);
  const jobs = new Map(); // session -> what the actor needs from outside

  const host = new Host(compiled, {
    ...hostOptions,
    system: "news",
    ...(clock ? { clock } : {}),
    ioProcessors: {
      http: deferred(() => host, async (request) => {
        const { session } = request;
        const job = jobs.get(String(session));
        if (!job) throw new Error("no such publication");
        const response = await perform(job, request);
        return response && ["response", { status: response.status, body: response.body }];
      }),
      // Never answered, and never failed: a progress send the handler
      // threw on would come back to the actor as error.communication.
      progress: {
        receive(send) {
          const job = jobs.get(String(send.session));
          if (!job) return;
          try {
            onProgress(job.key, send.event, progressData(job, send.data));
          } catch (error) {
            console.error("tinyactors-news: progress", error);
          }
        }
      }
    }
  });
  compiled.close();

  // One request, as the chart asked for it. An image is many: its pieces
  // (core's uploadImage), each answered piece told to the actor as
  // `image.progress` {sent, total} under the request's sendid, which
  // restarts its timeout. A newer attempt at an image (after a timeout)
  // takes over: the older one sends nothing more and answers nothing.
  async function perform(job, { event, data, sendid, traceparent, actor }) {
    const { index, revision } = data || {};
    // each request carries the step's trace (the traceparent header), so
    // the server's actors join it
    const plain = api();
    const client = traceparent ? { ...plain, send: (method, path, options = {}) => plain.send(method, path, { ...options, traceparent }) } : plain;
    const path = client.news(job.slug);
    if (event === "put.image") {
      const image = job.prepared.images[index];
      job.attempt = sendid;
      const current = () => job.attempt === sendid;
      return uploadImage(client, job.slug, image, await job.readBinary(image), {
        current,
        onProgress: (sent, total) => {
          if (!current()) return;
          try {
            actor.send("image.progress", { sent, total }, { sendid });
          } catch (_) {
            // The actor ended in the meantime.
          }
        }
      });
    }
    if (event === "put.draft")
      return client.send("PUT", path, { body: job.prepared.markdown, contentType: "text/markdown; charset=utf-8" });
    if (event === "post.publish")
      return client.send("POST", `${path}/publish`, { body: JSON.stringify({ revision }), contentType: "application/json" });
    if (event === "get.state") return client.send("GET", path);
    throw new Error(`http: no ${event}`);
  }

  // The chart names the image by its index; the plugin knows its name and
  // size (prepare()'s, the file's size in the vault), for the user.
  function progressData(job, data) {
    const out = { ...(data || {}) };
    const image = out.step === "images" && Number.isInteger(out.index) ? job.prepared.images[out.index] : null;
    if (image) Object.assign(out, { name: image.name, count: job.prepared.images.length, bytes: image.size ?? null });
    return out;
  }

  const running = new Map(); // name -> Promise of the outcome

  return {
    host,

    /**
     * Publishes a prepared note. Resolves with the actor's donedata:
     *   { outcome: "published", revision, post }
     *   { outcome: "failed", status, message, problems }
     *   { outcome: "cancelled" }                    Stop before the publish was sent
     *   { outcome: "stopped-watching", revision, waiting }   Stop after it was sent, or a day of watching: the post may still go live
     * Publishing a note that is already on its way joins that publication.
     */
    publish({ key, path, slug, prepared, readBinary }) {
      const name = nameOf(slug);
      if (running.has(name)) return running.get(name);
      const outcome = (async () => {
        // Written down before anything is sent: a publication the app
        // forgets is one it cannot finish after a restart.
        await outbox.remember({ key, path, slug, since: Date.now() });
        const params = { slug, images: prepared.images.map((image) => image.name) };
        for (const [option, param] of [["request", "requestTimeout"], ["giveUp", "giveUpAfter"], ["watchFirst", "watchFirst"], ["watchMost", "watchMost"]])
          if (timeouts[option]) params[param] = timeouts[option];
        const actor = host.spawn(CHART, { name, params });
        jobs.set(String(actor.id), { key, slug, prepared, readBinary });
        try {
          return { ...(await actor.done) };
        } finally {
          jobs.delete(String(actor.id));
          running.delete(name);
          await outbox.forget(key);
        }
      })();
      running.set(name, outcome);
      return outcome;
    },

    /** A new version of the chart: publications started from now on run it; those on their way finish on theirs. */
    loadChart(text) {
      const next = compile("publication.scxml", text);
      try {
        host.addImage(next.image);
      } finally {
        next.close();
      }
    },

    /** The device is back on the network: every publication waiting tries now. */
    online() {
      for (const name of running.keys()) find(host, name)?.send("online");
    },

    cancel(slug) {
      find(host, nameOf(slug))?.send("cancel");
    },

    actor: (slug) => find(host, nameOf(slug)),
    inFlight: () => [...running.keys()],
    close() {
      host.close();
    }
  };
}

module.exports = { startPublications, nameOf, tinyactors };
