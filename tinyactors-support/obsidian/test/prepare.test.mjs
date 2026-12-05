// A note becomes what the news API takes: prepare() over a note, its
// metadata and a vault; and back again: planImport() and newPostNote().
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { tfile, cacheFor, parse, dump, vault } from "./harness.mjs";

const require = createRequire(import.meta.url);
const { prepare, planImport, newPostNote, slugify, imageName, NewsError, SITES, siteOf, keyOf, postURL } = require("../src/core.js");

const isNews = (f) => f.path.startsWith("News/");
function run(path, text, paths = []) {
  const v = vault([path, ...paths]);
  return prepare({ file: v.files.get(path), text, cache: cacheFor(text) }, { resolve: v.resolve, parse, dump, isNews });
}
const front = (fields) => `---\n${Object.entries(fields).map(([k, v]) => `${k}: ${v}`).join("\n")}\n---\n`;
const base = { description: "What 0.6.0 changes for a binding author." };

test("slugs and image names fold accents, punctuation and case", () => {
  assert.equal(slugify("Hello, Falcon"), "hello-falcon");
  assert.equal(slugify("  Café & Crème Brûlée! "), "cafe-creme-brulee");
  assert.equal(imageName(tfile("assets/Pasted image 2026.PNG")), "pasted-image-2026.png");
  assert.equal(imageName(tfile("a/photo.jpeg")), "photo.jpeg");
});

test("the front matter goes out with the post's fields only (an old note's kind stays behind); the slug travels in the URL", () => {
  const out = run("News/Core 0.6.0.md", front({ ...base, slug: "core-0-6", kind: "how-to", draft: true, aliases: "[x]", tags: "[a]" }) + "\nBody.\n");
  assert.equal(out.slug, "core-0-6");
  assert.equal(out.markdown, '---\ntitle: "Core 0.6.0"\ndescription: "What 0.6.0 changes for a binding author."\ndraft: true\n---\n\nBody.\n');
});

test("a leading # heading is the title, and leaves the body", () => {
  const out = run("News/x.md", front(base) + "\n# The real title\n\nBody\n");
  assert.match(out.markdown, /^title: "The real title"$/m);
  assert.doesNotMatch(out.markdown, /^# /m);
  assert.match(out.markdown, /---\n\nBody\n$/);
});

test("embedded images go out by their site name, as Markdown images with their alt text", () => {
  const text = front(base) + [
    "", "![[assets/Cat photo.png|A cat on a mat]]",
    "![[Pasted image 20260901.png|A chart, 300 wide]]",
    "![A bird](assets/bird%20one.webp)", ""
  ].join("\n");
  const out = run("News/x.md", text, ["assets/Cat photo.png", "Pasted image 20260901.png", "assets/bird one.webp"]);
  assert.deepEqual(out.images.map((i) => [i.name, i.contentType, i.file.path]), [
    ["cat-photo.png", "image/png", "assets/Cat photo.png"],
    ["pasted-image-20260901.png", "image/png", "Pasted image 20260901.png"],
    ["bird-one.webp", "image/webp", "assets/bird one.webp"]
  ]);
  assert.match(out.markdown, /^!\[A cat on a mat\]\(cat-photo\.png\)$/m);
  assert.match(out.markdown, /^!\[A chart, 300 wide\]\(pasted-image-20260901\.png\)$/m);
  assert.match(out.markdown, /^!\[A bird\]\(bird-one\.webp\)$/m);
});

test("the same image twice is sent once; the share image is one of the images", () => {
  const out = run("News/x.md", front({ ...base, share_image: '"[[a.png]]"' }) + "\n![[a.png|one]]\n\n![[a.png|two]]\n", ["a.png"]);
  assert.equal(out.images.length, 1);
  assert.match(out.markdown, /^share_image: "a\.png"$/m);
});

test("the mood image is sent with the images though the post does not show it, by the name the site keeps", () => {
  const out = run("News/x.md", front({ ...base, mood_image: '"[[art/Forest Floor.JPG]]"' }) + "\nText.\n", ["art/Forest Floor.JPG"]);
  assert.deepEqual(out.images.map((image) => image.name), ["forest-floor.jpg"]);
  assert.equal(out.images[0].size, 1000, "with its size in the vault, for the panel and for what the server holds");
  assert.match(out.markdown, /^mood_image: "?forest-floor\.jpg"?$/m);
  assert.throws(() => run("News/x.md", front({ ...base, mood_image: '"[[nowhere.jpg]]"' }) + "\nText.\n", []), /^Error: mood_image: cannot find "nowhere\.jpg" in the vault$/);
});

test("links to news notes become links to their posts; to other notes, their words", () => {
  const text = front(base) + "\nSee [[Hello, Falcon]], [[Diary|my diary]] and [the docs](https://tinyactors.dev/docs/).\n";
  const out = run("News/x.md", text, ["News/Hello, Falcon.md", "Diary.md"]);
  assert.match(out.markdown, /See \[Hello, Falcon\]\(\/news\/hello-falcon\/\), my diary and \[the docs\]\(https:\/\/tinyactors\.dev\/docs\/\)\./);
});

test("nothing inside code is rewritten", () => {
  const out = run("News/x.md", front(base) + "\nInline `![[a.png]]` and\n\n```xml\n![[a.png]]\n[[Hello]]\n```\n", ["a.png", "News/Hello.md"]);
  assert.equal(out.images.length, 0);
  assert.match(out.markdown, /```xml\n!\[\[a\.png\]\]\n\[\[Hello\]\]\n```/);
});

test("everything the site cannot show is refused at once, with its line, before any request", () => {
  const text = front({ kind: "essay", slug: "Not A Slug" }) + [
    "", "![[missing.png|x]]", "![[doc.pdf|x]]", "![[big.png|x]]", "![[a.png]]",
    "![remote](https://example.com/x.png)", "![[sub/a.png|other]]", ""
  ].join("\n");
  const error = (() => { try { run("News/x.md", text, ["doc.pdf", tfile("big.png", 6 * 1024 * 1024), "a.png", "sub/a.png"]); } catch (e) { return e; } })();
  assert.ok(error instanceof NewsError);
  const lines = error.message.split("\n");
  for (const expected of [
    /"Not A Slug" is not a usable slug/,
    /line 6: cannot find the embedded file "missing.png"/,
    /line 7: the embedded file "doc.pdf" is not an image/,
    /line 8: .*big.png" is 6.0 MB; the site takes at most 5 MB/,
    /line 9: a.png has no alt text/,
    /line 10: "https:\/\/example.com\/x.png" is not in the vault/,
    /line 11: "a.png" and "sub\/a.png" are both stored as a.png/,
    /description: a post needs one/
  ]) assert.ok(lines.some((l) => expected.test(l)), `${expected} in\n${error.message}`);
});

test("a stale metadata cache is noticed, not trusted", () => {
  const text = front(base) + "\n![[a.png|x]]\n";
  const cache = cacheFor(text);
  cache.embeds[0].position.start.offset += 1;
  const v = vault(["News/x.md", "a.png"]);
  assert.throws(() => prepare({ file: v.files.get("News/x.md"), text, cache }, { resolve: v.resolve, parse, dump }), /changed while it was being read/);
});

test("import: the site's posts as notes, images by vault path, slug written down, existing notes left alone", () => {
  const posts = [
    { slug: "core-0-6", markdown: '---\ntitle: "Core 0.6.0"\ndescription: "d"\nshare_image: "chart.png"\nmood_image: "dusk.jpg"\n---\n\nText ![A \\[chart\\]](chart.png) and `![x](chart.png)`.\n',
      images: [{ name: "chart.png", url: "https://tinyactors.dev/images/news/core-0-6/chart.png" }, { name: "dusk.jpg", url: "https://tinyactors.dev/images/news/core-0-6/dusk.jpg" }] },
    { slug: "old", markdown: '---\ntitle: "Old"\n---\n\nOld.\n', images: [] }
  ];
  const plan = planImport(posts, { folder: "News/", existing: (slug) => slug === "old", parse, dump });
  assert.deepEqual(plan.skipped, ["old"]);
  assert.equal(plan.create.length, 1);
  const [note] = plan.create;
  assert.equal(note.path, "News/Core 0.6.0.md");
  assert.match(note.content, /^slug: "core-0-6"$/m);
  assert.match(note.content, /^share_image: "\[\[News\/attachments\/core-0-6\/chart\.png\]\]"$/m);
  assert.match(note.content, /^mood_image: "\[\[News\/attachments\/core-0-6\/dusk\.jpg\]\]"$/m);
  assert.match(note.content, /Text !\[\[News\/attachments\/core-0-6\/chart\.png\|A \[chart\]\]\] and `!\[x\]\(chart\.png\)`\./);
  assert.deepEqual(note.images, [{ url: "https://tinyactors.dev/images/news/core-0-6/chart.png", path: "News/attachments/core-0-6/chart.png" },
    { url: "https://tinyactors.dev/images/news/core-0-6/dusk.jpg", path: "News/attachments/core-0-6/dusk.jpg" }]);
});

test("an imported note prepared again is the post it came from", () => {
  const markdown = '---\ntitle: "Core 0.6.0"\ndescription: "What changed."\n---\n\nText.\n\n![A chart](chart.png)\n';
  const [note] = planImport([{ slug: "core-0-6", markdown, images: [{ name: "chart.png", url: "u" }] }], { folder: "News", existing: () => false, parse, dump }).create;
  const out = run(note.path, note.content, ["News/attachments/core-0-6/chart.png"]);
  assert.equal(out.slug, "core-0-6");
  assert.equal(out.markdown, markdown);
});

test("a new post: every field there, a draft, or the problems with what was typed", () => {
  const note = newPostNote({ title: "Hello, 0.6.0!", description: "What is new." }, dump);
  assert.deepEqual(note.problems, []);
  assert.equal(note.fileName, "Hello, 0.6.0!.md");
  assert.equal(note.content, '---\ntitle: "Hello, 0.6.0!"\ndescription: "What is new."\nslug: "hello-0-6-0"\ndraft: true\n---\n\n');
  assert.deepEqual(newPostNote({ title: "", description: "" }, dump).problems.length, 2);
});

test("a drawing (.svg) goes out as image/svg+xml, written into the page by the site", () => {
  const out = run("News/x.md", front(base) + "\n![[charts/Updater flow.svg|The updater's states]]\n", ["charts/Updater flow.svg"]);
  assert.deepEqual(out.images.map((i) => [i.name, i.contentType]), [["updater-flow.svg", "image/svg+xml"]]);
  assert.match(out.markdown, /^!\[The updater's states\]\(updater-flow\.svg\)$/m);
});

test("the folder names the site: News/tinyscript/ publishes to tinyscript, its keys and links say so", async () => {
  assert.equal(siteOf("News/Core 0.6.0.md", "News/"), "tinyactors");
  assert.equal(siteOf("News/tinyscript/First release.md", "News"), "tinyscript");
  assert.equal(siteOf("News/unknown/x.md", "News"), "tinyactors");
  assert.equal(keyOf("tinyscript", "first-release"), "tinyscript.first-release");
  assert.equal(postURL("tinyscript.first-release"), "https://tinyscript.tinyactors.dev/news/first-release/");
  assert.equal(postURL("core-0-6", "http://localhost:4000/"), "http://localhost:4000/news/core-0-6/");

  // a link to a post of another site is that post's whole URL; to one of its own, its path
  const v = vault(["News/tinyscript/x.md", "News/tinyscript/Second.md", "News/Core 0.6.0.md"]);
  const site = (f) => siteOf(f.path, "News");
  const slugFor = (f) => keyOf(site(f), slugify(f.basename));
  const text = front(base) + "\nSee [[Second]] and [[Core 0.6.0]].\n";
  const out = prepare({ file: v.files.get("News/tinyscript/x.md"), text, cache: cacheFor(text) },
    { resolve: v.resolve, parse, dump, isNews: (f) => f.path.startsWith("News/"), slugFor, siteOf: site });
  assert.match(out.markdown, /See \[Second\]\(\/news\/second\/\) and \[Core 0\.6\.0\]\(https:\/\/tinyactors\.dev\/news\/core-0-6-0\/\)\./);

  // import puts a tinyscript post in its folder
  const plan = planImport([{ slug: "tinyscript.first-release", markdown: '---\ntitle: "First release"\n---\n\nHi.\n', images: [] }],
    { folder: "News", existing: () => false, parse, dump });
  assert.equal(plan.create[0].path, "News/tinyscript/First release.md");
  assert.match(plan.create[0].content, /^slug: "first-release"$/m);

  // the plugin and the server agree on the sites
  const server = await import("../../lib/news/post.mjs");
  assert.deepEqual(SITES, Object.fromEntries(Object.entries(server.SITES).map(([k, v]) => [k, v.origin])));
});
