// The news panel's model (src/panel.js): the server's post and the
// publication actor's progress in words, the last problems as rows that
// name the note's lines, and what the buttons offer; and prepare()'s map
// from the Markdown sent back to the note.
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { cacheFor, parse, dump, vault } from "./harness.mjs";

const require = createRequire(import.meta.url);
const { panelModel, problemRows, noteLine, localLabel, localProgress, uploadLabel, uploadProgress, failureNotice } = require("../src/panel.js");
const { prepare } = require("../src/core.js");

const file = { path: "News/Core 0.6.0.md", name: "Core 0.6.0" };
const base = { file, isNews: true, folder: "News", signedIn: true, slug: "core-0-6", site: "https://tinyactors.dev/", local: null, last: null, lines: null, preview: null };
const post = (fields) => ({ post: { slug: "core-0-6", state: "draft", revision: "r1", publishedRevision: null, url: "https://tinyactors.dev/news/core-0-6/", problems: [], preview: null, failure: null, ...fields } });

test("problem rows: 'line N: message' strings, the server's {line, message}, and lines of their own", () => {
  assert.deepEqual(problemRows([
    "line 7: a heading of more than 8 words",
    "description: a post needs one",
    { line: 3, message: "a sentence of 31 words" },
    { line: 0, message: "the build did not finish" },
    "",
    null
  ]), [
    { line: 7, message: "a heading of more than 8 words" },
    { line: null, message: "description: a post needs one" },
    { line: 3, message: "a sentence of 31 words" },
    { line: null, message: "the build did not finish" }
  ]);
  assert.deepEqual(problemRows(["line 9: x"], (line) => line + 2), [{ line: 11, message: "x" }]);
  assert.deepEqual(problemRows(["line 9: x"], () => null), [{ line: null, message: "x" }], "a line that maps nowhere is no row to tap");
});

test("a line of the Markdown sent is found in the note: the front matter rewritten, blank lines and the # title dropped", () => {
  const text = [
    "---", "title: x", "description: y", "aliases: [a]", "tags: [b]", "slug: core-0-6", "---",
    "", "", "# The real title", "", "First paragraph.", "", "## A section", "Second."
  ].join("\n");
  const v = vault(["News/x.md"]);
  const out = prepare({ file: v.files.get("News/x.md"), text, cache: cacheFor(text) }, { resolve: v.resolve, parse, dump });
  const sent = out.markdown.split("\n");
  const note = text.split("\n");
  for (const wanted of ["First paragraph.", "## A section", "Second."]) {
    const at = sent.indexOf(wanted) + 1;
    assert.equal(note[noteLine(out.lines, at) - 1], wanted, wanted);
  }
  assert.equal(noteLine(out.lines, 1), 1, "the front matter is the note's, at its top");
  assert.equal(noteLine(out.lines, 0), null, "line 0 is the post as a whole");
  assert.equal(noteLine(null, 5), null, "no map, no line");
});

test("the server's states and the actor's progress, in words", () => {
  assert.equal(panelModel({ ...base, server: post({ state: "publishing" }) }).server.label, "publishing: the website is being built and deployed");
  assert.equal(panelModel({ ...base, server: post({ state: "failed", failure: { stage: "deploy", problems: [] } }) }).server.label, "failed at deploy");
  assert.match(panelModel({ ...base, server: post({ state: "published", revision: "r2", publishedRevision: "r1" }) }).server.label, /changes the site does not/);
  assert.equal(panelModel({ ...base, server: { missing: true } }).server.label, "not on the server yet");
  assert.equal(panelModel({ ...base, server: null }).server.label, "asking the server…");
  assert.equal(localLabel({ phase: "preparing" }), "preparing the note");
  assert.equal(localLabel({ event: "sending", data: { step: "images", what: "a.png (1/2)", attempt: 1 } }), "uploading a.png (1/2)");
  assert.equal(localLabel({ event: "sending", data: { step: "draft", what: "the draft", attempt: 3 } }), "saving the draft (attempt 3)");
  assert.equal(localLabel({ event: "waiting", data: { step: "publish", what: "the publish", seconds: 8, why: "HTTP 502" } }),
    "could not send the publish: HTTP 502; trying again in 8 s, or as soon as the device is back online");
  assert.equal(localLabel({ event: "building", data: { state: "publishing", watches: 3 } }), "watching the website build (check 3)");
  assert.equal(panelModel({ ...base, server: post({}), local: { event: "waiting", data: { what: "x", why: "y", seconds: 2 } } }).local.retrying, true);
});

test("the last problems: a failed publish's by the line map it was sent with, the note's own as they are, the server's, each once", () => {
  const lines = { markdown: 6, note: 10 };
  const failed = panelModel({ ...base, server: post({ problems: [{ line: 8, message: "a heading of more than 8 words" }] }), lines,
    last: { outcome: "failed", message: "the server found problems in the note", problems: ["line 8: a heading of more than 8 words"], lines } });
  assert.deepEqual(failed.problems, [{ line: 12, message: "a heading of more than 8 words" }]);

  const refused = panelModel({ ...base, server: { missing: true }, last: { outcome: "refused", message: "line 4: ...", problems: ["line 4: cannot find the embedded file \"x.png\"", "description: a post needs one"] } });
  assert.deepEqual(refused.problems, [{ line: 4, message: "cannot find the embedded file \"x.png\"" }, { line: null, message: "description: a post needs one" }]);

  const noLines = panelModel({ ...base, server: post({}), last: { outcome: "failed", message: "HTTP 403 from a proxy", problems: [] } });
  assert.deepEqual(noLines.problems, [{ line: null, message: "HTTP 403 from a proxy" }]);

  const build = panelModel({ ...base, lines, server: post({ state: "failed", failure: { stage: "build", problems: [{ line: 9, message: "a sentence of 31 words", slug: "core-0-6" }] } }) });
  assert.deepEqual(build.problems, [{ line: 13, message: "a sentence of 31 words" }]);

  assert.deepEqual(panelModel({ ...base, server: post({}), last: { outcome: "published", problems: [] } }).problems, []);
});

test("buttons, the link and polling follow the state", () => {
  const draft = panelModel({ ...base, server: post({}) });
  assert.deepEqual(draft.actions, { signIn: false, publish: true, cancel: false, unpublish: false, preview: true });
  assert.equal(draft.link, null);
  assert.equal(draft.poll, false);

  const live = panelModel({ ...base, server: post({ state: "published", publishedRevision: "r1", url: undefined }) });
  assert.equal(live.link, "https://tinyactors.dev/news/core-0-6/");
  assert.equal(live.actions.unpublish, true);

  const building = panelModel({ ...base, server: post({ state: "publishing", publishedRevision: "r0" }) });
  assert.equal(building.poll, true);
  assert.equal(building.actions.publish, false);
  assert.equal(building.actions.unpublish, false);
  assert.equal(panelModel({ ...base, server: post({ state: "unpublishing" }) }).poll, true);

  const running = panelModel({ ...base, server: post({}), local: { phase: "preparing" } });
  assert.equal(running.actions.publish, false);
  assert.equal(running.actions.cancel, true);

  const out = panelModel({ ...base, signedIn: false, server: null });
  assert.deepEqual(out.actions, { signIn: true, publish: false, cancel: false, unpublish: false, preview: false });
  assert.match(out.server.label, /^signed out/);

  assert.equal(panelModel({ ...base, file: null }).kind, "empty");
  assert.match(panelModel({ ...base, isNews: false }).message, /not a news note: news notes live in News\//);

  const fetched = { title: "t", description: "d", url: "u", fix: [] };
  assert.equal(panelModel({ ...base, server: post({ preview: { title: "old" } }), preview: fetched }).preview, fetched, "the preview fetched beats the post's own");
});

test("a failed publish's Notice is a pointer to the panel", () => {
  assert.equal(failureNotice(2, "the server found problems in the note"), "Not published: 2 problems, see the news panel.");
  assert.equal(failureNotice(1, "x"), "Not published: 1 problem, see the news panel.");
  assert.equal(failureNotice(0, "HTTP 403 from a proxy"), "Not published: HTTP 403 from a proxy. See the news panel.");
});

// Just enough of Obsidian's element helpers to draw the panel under Node.
function element(tag = "div", options = {}) {
  const el = { tag, children: [], attr: { ...(options.attr || {}) }, cls: options.cls || "", text: options.text || "", href: options.href };
  const make = (t) => (o = {}) => {
    const child = element(t, o);
    el.children.push(child);
    return child;
  };
  Object.assign(el, { createDiv: make("div"), createSpan: make("span"), createEl: (t, o) => make(t)(o), empty: () => (el.children = []), addClass: (c) => (el.cls += ` ${c}`) });
  return el;
}
const walk = (el) => [el, ...el.children.flatMap(walk)];
const textOf = (el) => walk(el).map((e) => e.text).join("");

test("the panel draws the model: tappable problem rows with their lines, the link, the buttons", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const { NewsPanelView } = loadPlugin();
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  const plugin = {
    isNews: () => true, folder: () => "News", signedIn: () => true, slugFor: () => "x",
    settings: { site: "https://tinyactors.dev" }, inFlight: new Map(),
    last: new Map([[note.path, { outcome: "failed", message: "m", problems: ["line 8: too long"], lines: { markdown: 6, note: 10 } }]])
  };
  const view = new NewsPanelView({}, plugin);
  Object.assign(view, { contentEl: element(), registerInterval: () => {} });
  view.file = note;
  view.server = { post: { state: "published", revision: "r1", publishedRevision: "r1", url: "https://tinyactors.dev/news/x/", problems: [],
                          preview: { title: "T", description: "D", url: "https://tinyactors.dev/news/x/", fix: ["the description is short"] } } };
  view.draw();
  const all = walk(view.contentEl);
  const row = all.find((e) => e.attr["data-action"] === "line");
  assert.equal(row.attr["data-line"], "12");
  assert.equal(textOf(row), "line 12: too long");
  assert.deepEqual(all.filter((e) => e.tag === "button").map((e) => e.attr["data-action"]), ["publish", "unpublish", "reload", "preview"]);
  assert.equal(all.find((e) => e.attr["data-action"] === "open-site").attr["data-url"], "https://tinyactors.dev/news/x/");
  assert.match(textOf(view.contentEl), /the description is short/);
});

test("a save as you type that did not go through: the note's own problems as rows, or the error", () => {
  const refused = panelModel({ ...base, server: post({}), draft: { problems: ["line 4: cannot find the embedded file \"x.png\"", "description: a post needs one"] } });
  assert.deepEqual(refused.problems, [{ line: 4, message: "cannot find the embedded file \"x.png\"" }, { line: null, message: "description: a post needs one" }]);
  assert.equal(refused.saveError, null);
  assert.equal(panelModel({ ...base, server: post({}), draft: { error: "could not reach the server" } }).saveError, "could not reach the server");
});

test("as you type, the panel saves the draft and shows the answer; not while the note is on its way", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const { NewsPanelView } = loadPlugin();
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  const saved = [];
  const answer = { state: "draft", revision: "r2", publishedRevision: null, problems: [{ line: 7, message: "too long" }], preview: { title: "T", fix: [] } };
  const plugin = {
    isNews: () => true, folder: () => "News", signedIn: () => true, slugFor: () => "x",
    settings: { site: "https://tinyactors.dev" }, inFlight: new Map(), last: new Map(),
    prepareFresh: async () => ({ slug: "x", markdown: "md", lines: { markdown: 5, note: 8 } }),
    api: async () => ({ save: async (slug, markdown) => (saved.push([slug, markdown]), answer) })
  };
  const view = new NewsPanelView({}, plugin);
  Object.assign(view, { contentEl: element(), registerInterval: () => {} });
  view.file = note;
  await view.saveDraft();
  assert.deepEqual(saved, [["x", "md"]]);
  assert.equal(view.server.post, answer);
  assert.equal(view.preview, answer.preview);
  const row = walk(view.contentEl).find((e) => e.attr["data-action"] === "line");
  assert.equal(row.attr["data-line"], "10", "the answer's line, in the note");

  plugin.inFlight.set(note.path, { phase: "preparing" });
  await view.saveDraft();
  view.server = { post: { ...answer, state: "publishing" } };
  plugin.inFlight.clear();
  await view.saveDraft();
  assert.equal(saved.length, 1, "nothing saved while a publication or a build is on its way");
});

test("a share preview pane restored from a saved workspace is closed on load", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const Plugin = loadPlugin();
  const leaves = ["tinyactors-news-share-preview", "markdown", "tinyactors-news-panel"].map((type) => ({ type, getViewState: () => ({ type }), detach() { this.gone = true; } }));
  const plugin = new Plugin();
  plugin.app = { workspace: { iterateAllLeaves: (fn) => leaves.forEach(fn) } };
  plugin.forgetOldViews();
  assert.deepEqual(leaves.map((l) => !!l.gone), [true, false, false]);
});

test("Open news panel makes the panel in the right sidebar, reveals it and follows the note open now", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const Plugin = loadPlugin();
  const { NewsPanelView } = Plugin;
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  const followed = [];
  const leaf = { revealed: false, async setViewState(state) {
    this.state = state;
    this.view = Object.assign(Object.create(NewsPanelView.prototype), { file: null, follow: (file) => followed.push(file.path) });
  } };
  const plugin = new Plugin();
  plugin.activeNote = () => note;
  plugin.app = { workspace: { getLeavesOfType: () => [], getRightLeaf: () => leaf, revealLeaf: async (l) => { l.revealed = true; } } };
  assert.equal(typeof plugin.showPanel, "function");
  await plugin.showPanel();
  assert.equal(leaf.state.type, "tinyactors-news-panel");
  assert.equal(leaf.revealed, true);
  assert.deepEqual(followed, ["News/x.md"]);
});

test("every method the panel and the commands call on the plugin exists", async () => {
  const { readFileSync } = await import("node:fs");
  const { loadPlugin } = await import("./harness.mjs");
  const Plugin = loadPlugin();
  const source = readFileSync(new URL("../src/main.js", import.meta.url), "utf8");
  const body = (name) => {
    const start = source.indexOf(`class ${name} `);
    return source.slice(start, source.indexOf("\n}\n", start));
  };
  // Obsidian's own, which the base classes give (Plugin, ItemView).
  const obsidians = new Set(["saveData", "loadData", "close", "open", "addSettingTab", "registerObsidianProtocolHandler", "addRibbonIcon",
    "addCommand", "registerView", "registerEvent", "registerDomEvent", "registerInterval"]);
  const called = (text) => new Set([...text.matchAll(/\bthis\.(\w+)\(/g)].map((m) => m[1]));
  // Fields that hold functions (debounced ones), set in the constructor.
  const fields = new Set(["noteChanged", "autosave"]);
  const missing = [
    ...[...called(body("NewsPlugin")), ...[...source.matchAll(/\b(?:plugin|this\.plugin)\.(\w+)\(/g)].map((m) => m[1])]
      .filter((name) => !obsidians.has(name) && typeof Plugin.prototype[name] !== "function").map((name) => `plugin.${name}`),
    ...[...called(body("NewsPanelView"))]
      .filter((name) => !obsidians.has(name) && !fields.has(name) && typeof Plugin.NewsPanelView.prototype[name] !== "function").map((name) => `view.${name}`)
  ];
  assert.deepEqual(missing, [], "a method called on this, the plugin or the view that nobody defines throws when it is reached");
});

// The plugin as publishNote and the panel see it: a note, a server that
// keeps images by name and size, a vault that reads them, panels that
// record what they were told.
async function pluginWith({ images = [], publish } = {}) {
  const { loadPlugin } = await import("./harness.mjs");
  const Plugin = loadPlugin();
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  const plugin = new Plugin();
  const told = [];
  const view = Object.assign(Object.create(Plugin.NewsPanelView.prototype), { changed: (path, what) => told.push([path, plugin.inFlight.get(path)]) });
  Object.assign(plugin, {
    app: { workspace: { getLeavesOfType: () => [{ view }] } },
    settings: { site: "https://tinyactors.dev", published: {}, outbox: {} },
    inFlight: new Map(), last: new Map(),
    showPanel: () => {}, saveData: async () => {}, announce: () => {},
    api: async () => ({ base: "https://mcp.tinyactors.dev" }),
    logins: async () => ({ token: () => "t" }),
    prepareFresh: async () => ({ slug: "x", markdown: "md", lines: null, images }),
    publications: async () => ({ publish: publish || (async () => ({ outcome: "published", post: {} })) })
  });
  return { Plugin, plugin, note, told };
}

test("publishing says what it does before the actor runs, and does not stop at 'preparing the note'", async () => {
  const { plugin, note, told } = await pluginWith();
  await plugin.publishNote(note);
  const phases = told.map(([, local]) => local && local.phase).filter(Boolean);
  assert.deepEqual([...new Set(phases)], ["preparing", "signing", "reading", "starting"]);
  assert.equal(plugin.inFlight.size, 0, "nothing left in flight");
  assert.equal(plugin.last.get(note.path).outcome, "published");
  assert.equal(localLabel({ phase: "starting" }), "starting the publisher (the first time on this device takes a moment)");
  assert.equal(localLabel({ phase: "reading" }), "reading the note");
});

test("the actor's progress reaches the panel, and the outbox's note of it is a phase of its own", async () => {
  let plugin;
  const { plugin: p, note, told } = await pluginWith({
    publish: async ({ key }) => {
      plugin.stage(key, "remembering");
      plugin.progress(key, "sending", { step: "images", index: 0, name: "1000041456.jpg", count: 2, bytes: 3.4 * 1048576, attempt: 1, what: "1000041456.jpg (1/2)" });
      plugin.stage(key, "starting"); // a phase never replaces the actor's word
      return { outcome: "published", post: {} };
    }
  });
  plugin = p;
  await plugin.publishNote(note);
  const labels = told.map(([, local]) => localLabel(local)).filter(Boolean);
  assert.ok(labels.includes("writing down the publication, so it survives a restart"));
  assert.ok(labels.includes("uploading 1000041456.jpg (1/2, 3.4 MB)"));
  assert.equal(labels.at(-1), "uploading 1000041456.jpg (1/2, 3.4 MB)");
});

test("an image's label names it, its place and its size", () => {
  assert.equal(uploadLabel({ name: "1000041456.jpg", index: 1, count: 2, bytes: 3565158 }), "uploading 1000041456.jpg (1/2, 3.4 MB)");
  assert.equal(uploadLabel({ name: "a.png", index: 2, count: 2, bytes: 524288 }), "uploading a.png (2/2, 512 KB)");
  assert.equal(uploadLabel({ name: "a.png", index: 1, count: 1, bytes: null }), "uploading a.png (1/1)");
  assert.equal(localLabel({ event: "sending", data: { step: "images", index: 1, count: 2, name: "b.webp", bytes: 2 * 1048576, attempt: 2, what: "b.webp (2/2)" } }),
    "uploading b.webp (2/2, 2.0 MB) (attempt 2)");
});

test("save as you type uploads the images the server does not hold, one at a time, then the draft", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const { NewsPanelView, imagesToSend } = loadPlugin();
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  const images = [
    { name: "1000041456.jpg", contentType: "image/jpeg", size: 3565158, file: { path: "a/1000041456.jpg" } },
    { name: "1000041477.jpg", contentType: "image/jpeg", size: 4194304, file: { path: "a/1000041477.jpg" } },
    { name: "chart.png", contentType: "image/png", size: 2000, file: { path: "a/chart.png" } }
  ];
  const log = [];
  const seen = [];
  let view;
  const held = [{ name: "chart.png", size: 2000, sha256: "c" }, { name: "1000041477.jpg", size: 99, sha256: "old" }];
  const plugin = {
    isNews: () => true, folder: () => "News", signedIn: () => true, slugFor: () => "x",
    settings: { site: "https://tinyactors.dev" }, inFlight: new Map(), last: new Map(),
    prepareFresh: async () => ({ slug: "x", markdown: "md", lines: { markdown: 5, note: 8 }, images }),
    readImage: async (image) => `bytes of ${image.name}`,
    api: async () => ({
      image: async (slug, image, bytes) => {
        seen.push(textOf(view.contentEl).match(/uploading [^\n]*?\)/)?.[0]);
        log.push(`PUT ${slug}/images/${image.name} ${bytes}`);
      },
      save: async (slug) => (log.push(`PUT ${slug}`), { state: "draft", revision: "r2", problems: [], images: images.map(({ name, size }) => ({ name, size })), preview: null })
    })
  };
  view = new NewsPanelView({}, plugin);
  Object.assign(view, { contentEl: element(), registerInterval: () => {} });
  view.file = note;
  view.server = { post: { state: "draft", revision: "r1", problems: [{ line: 3, message: "the mood image 1000041477.jpg is not uploaded" }], images: held } };
  await view.saveDraft();
  assert.deepEqual(log, ["PUT x/images/1000041456.jpg bytes of 1000041456.jpg", "PUT x/images/1000041477.jpg bytes of 1000041477.jpg", "PUT x"],
    "the image the server holds with that size is not sent again; one of another size is");
  assert.deepEqual(seen, ["uploading 1000041456.jpg (1/2, 3.4 MB)", "uploading 1000041477.jpg (2/2, 4.0 MB)"], "each upload is shown while it runs");
  assert.doesNotMatch(textOf(view.contentEl), /uploading/, "and gone once it is done");

  log.length = 0;
  await view.saveDraft();
  assert.deepEqual(log, ["PUT x"], "the server's answer says what it holds now: nothing to send again");

  assert.equal(imagesToSend(images, null).length, 3, "no post read: every image, the server keeps them by hash");
  assert.equal(imagesToSend([{ name: "a.png", size: null }], { images: [{ name: "a.png", size: 5 }] }).length, 1, "a size not known: sent");
});

test("save as you type: one at a time, once more if the note changed meanwhile; an upload that fails is said, and nothing is saved", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const { NewsPanelView } = loadPlugin();
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  let release;
  const gate = new Promise((resolve) => (release = resolve));
  const log = [];
  let fail = false;
  const plugin = {
    isNews: () => true, folder: () => "News", signedIn: () => true, slugFor: () => "x",
    settings: { site: "https://tinyactors.dev" }, inFlight: new Map(), last: new Map(),
    prepareFresh: async () => ({ slug: "x", markdown: "md", lines: null, images: [{ name: "a.jpg", size: 10, contentType: "image/jpeg" }] }),
    readImage: async () => "bytes",
    api: async () => ({
      image: async () => {
        log.push("image");
        if (fail) throw new Error("HTTP 413");
        await gate;
      },
      save: async () => (log.push("save"), { state: "draft", problems: [], images: [] })
    })
  };
  const view = new NewsPanelView({}, plugin);
  Object.assign(view, { contentEl: element(), registerInterval: () => {} });
  view.file = note;
  const first = view.saveDraft();
  await new Promise((r) => setImmediate(r));
  view.saveDraft();
  view.saveDraft();
  assert.deepEqual(log, ["image"], "a second save waits for the first");
  release();
  await first;
  assert.deepEqual(log, ["image", "save", "image", "save"], "and runs once after it, however many changes came");

  log.length = 0;
  fail = true;
  await view.saveDraft();
  assert.deepEqual(log, ["image"]);
  assert.match(textOf(view.contentEl), /not saved: could not upload a\.jpg: HTTP 413/);

  log.length = 0;
  fail = false;
  plugin.inFlight.set(note.path, { phase: "reading" });
  await view.saveDraft();
  assert.deepEqual(log, [], "nothing while a publication of the note is on its way");
});

test("while a publication is on its way the server's 'not uploaded' is not shown; once the post is read again after it, it is", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const { NewsPanelView } = loadPlugin();
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  const stale = { state: "draft", revision: "r1", problems: [{ line: 1, message: "the mood image 1000041477.jpg is not uploaded" }, { line: 9, message: "a heading with no words" }], images: [] };
  let answer = stale;
  const plugin = {
    isNews: () => true, folder: () => "News", signedIn: () => true, slugFor: () => "x",
    settings: { site: "https://tinyactors.dev" }, inFlight: new Map(), last: new Map(),
    prepareFresh: async () => ({ slug: "x", markdown: "md", lines: null, images: [] }),
    api: async () => ({ get: async () => answer })
  };
  const view = new NewsPanelView({}, plugin);
  Object.assign(view, { contentEl: element(), registerInterval: () => {} });
  view.file = note;
  view.server = { post: stale };
  view.draw();
  assert.match(textOf(view.contentEl), /is not uploaded/, "shown when nothing is on its way");

  plugin.inFlight.set(note.path, { event: "sending", data: { step: "images", index: 0, count: 1, name: "1000041477.jpg", bytes: 1048576, attempt: 1 } });
  view.draw();
  assert.doesNotMatch(textOf(view.contentEl), /is not uploaded/);
  assert.match(textOf(view.contentEl), /a heading with no words/, "the server's other problems stay");

  plugin.inFlight.clear();
  view.draw();
  assert.doesNotMatch(textOf(view.contentEl), /is not uploaded/, "not until the post was read again");
  await view.load({ server: true });
  assert.match(textOf(view.contentEl), /is not uploaded/, "the post read again still says it: shown");

  const model = panelModel({ ...base, server: post({ problems: [{ line: 2, message: "the image a.png is not uploaded" }] }), uploading: { name: "a.png", index: 1, count: 1, bytes: 10 } });
  assert.deepEqual(model.problems, [], "a save as you type uploading settles it too");
  assert.equal(model.saving, "uploading a.png (1/1, 1 KB)");
});

test("an image's progress bar: the bytes the server holds of it, of its size, by name and place", () => {
  assert.deepEqual(uploadProgress({ name: "1000041456.jpg", index: 1, count: 2, sent: 122880, total: 396288 }),
    { value: 122880, max: 396288, text: "1000041456.jpg (1/2) 120 of 387 KB" });
  assert.equal(uploadProgress({ name: "a.jpg", index: 2, count: 2, sent: 1.2 * 1048576, total: 3.4 * 1048576 }).text, "a.jpg (2/2) 1.2 of 3.4 MB");
  assert.deepEqual(uploadProgress({ name: "a.jpg", index: 1, count: 1, bytes: 2048 }), { value: 0, max: 2048, text: "a.jpg (1/1) 0 of 2 KB" }, "before the first answer: none of the file's size");
  assert.equal(uploadProgress({ name: "a.jpg", index: 1, count: 1, bytes: null }), null, "no size, no bar");
  const data = { step: "images", index: 0, name: "1000041456.jpg", count: 2, bytes: 396288, what: "1000041456.jpg (1/2)" };
  assert.deepEqual(localProgress({ event: "uploading", data: { ...data, sent: 65536, total: 396288 } }), { value: 65536, max: 396288, text: "1000041456.jpg (1/2) 64 of 387 KB" });
  assert.equal(localLabel({ event: "uploading", data: { ...data, sent: 65536, total: 396288 } }), "uploading 1000041456.jpg (1/2, 387 KB)", "the step's label stays");
  assert.equal(localProgress({ event: "sending", data: { ...data, attempt: 1 } }).value, 0);
  assert.equal(localProgress({ event: "sending", data: { step: "draft", what: "the draft", attempt: 1 } }), null);
  assert.equal(localProgress({ event: "waiting", data: { ...data, seconds: 2, why: "x" } }), null);
  assert.equal(localProgress({ phase: "reading" }), null);
});

test("the panel draws a progress bar under the step while an image uploads, moved by each piece", async () => {
  const { loadPlugin } = await import("./harness.mjs");
  const { NewsPanelView } = loadPlugin();
  const note = { path: "News/x.md", basename: "x", extension: "md" };
  const bars = [];
  let view;
  const plugin = {
    isNews: () => true, folder: () => "News", signedIn: () => true, slugFor: () => "x",
    settings: { site: "https://tinyactors.dev" }, inFlight: new Map(), last: new Map(),
    prepareFresh: async () => ({ slug: "x", markdown: "md", lines: null, images: [{ name: "1000041456.jpg", contentType: "image/jpeg", size: 396288 }] }),
    readImage: async () => "bytes",
    api: async () => ({
      image: async (slug, image, bytes, { onProgress }) => {
        for (const sent of [0, 65536, 131072, 396288]) {
          onProgress(sent, 396288);
          const bar = walk(view.contentEl).find((e) => e.tag === "progress");
          bars.push([bar.attr.value, bar.attr.max, textOf(view.contentEl).match(/1000041456\.jpg \(1\/1\) [\d.]+ of 387 KB/)?.[0]]);
        }
        return { answer: "image.saved" };
      },
      save: async () => ({ state: "draft", problems: [], images: [{ name: "1000041456.jpg", size: 396288 }] })
    })
  };
  view = new NewsPanelView({}, plugin);
  Object.assign(view, { contentEl: element(), registerInterval: () => {} });
  view.file = note;
  await view.saveDraft();
  assert.deepEqual(bars, [["0", "396288", "1000041456.jpg (1/1) 0 of 387 KB"], ["65536", "396288", "1000041456.jpg (1/1) 64 of 387 KB"],
    ["131072", "396288", "1000041456.jpg (1/1) 128 of 387 KB"], ["396288", "396288", "1000041456.jpg (1/1) 387 of 387 KB"]]);
  assert.ok(!walk(view.contentEl).some((e) => e.tag === "progress"), "gone once the image is up");

  // a publication's image: the bar under its "Here:" step, named for screen readers
  plugin.inFlight.set(note.path, { event: "uploading", data: { step: "images", index: 0, name: "1000041456.jpg", count: 2, bytes: 396288, sent: 122880, total: 396288, what: "1000041456.jpg (1/2)" } });
  view.draw();
  const all = walk(view.contentEl);
  const bar = all.find((e) => e.tag === "progress");
  assert.deepEqual([bar.attr.value, bar.attr.max, bar.attr["aria-label"], bar.attr["aria-valuenow"]],
    ["122880", "396288", "1000041456.jpg (1/2) 120 of 387 KB", "122880"]);
  const here = all.findIndex((e) => e.text === "uploading 1000041456.jpg (1/2, 387 KB)");
  assert.ok(here >= 0 && here < all.indexOf(bar), "under the step's label");
  assert.match(textOf(view.contentEl), /1000041456\.jpg \(1\/2\) 120 of 387 KB/);
});
