// The news panel's model (src/panel.js): the server's post and the
// publication actor's progress in words, the last problems as rows that
// name the note's lines, and what the buttons offer; and prepare()'s map
// from the Markdown sent back to the note.
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { cacheFor, parse, dump, vault } from "./harness.mjs";

const require = createRequire(import.meta.url);
const { panelModel, problemRows, noteLine, localLabel, failureNotice } = require("../src/panel.js");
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
  const called = new Set([...source.matchAll(/\b(?:plugin|this\.plugin)\.(\w+)\(/g), ...source.matchAll(/=> this\.(\w+)\(/g)].map((m) => m[1]));
  // Obsidian's own, which its base classes give (Plugin, Modal).
  const obsidians = new Set(["saveData", "loadData", "close", "open"]);
  const missing = [...called].filter((name) => !obsidians.has(name) && typeof Plugin.prototype[name] !== "function" && typeof NewsPanelProto()[name] !== "function");
  function NewsPanelProto() { return Plugin.NewsPanelView.prototype; }
  assert.deepEqual(missing, []);
});
