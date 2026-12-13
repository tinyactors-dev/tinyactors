"use strict";

// What a news post *is*, with no Obsidian in it: a note turned into the
// Markdown and images tinyactors-support takes (prepare), the site's posts
// turned back into notes (planImport), a new post's note (newPostNote), and
// the HTTP client of the news API (client), which signs its requests with
// the login actor's token and asks that actor for a fresh one on a 401.
//
// main.js gives these Obsidian's parts (the metadata cache's links, its
// YAML, its HTTP request); test/ gives them stand-ins and runs them under plain
// Node.

// The server's rules, restated so a bad note fails in the vault, before any
// request, with a message about the note rather than about HTTP
// (docs/adr/0023-news-published-from-obsidian.md, decisions 2, 3 and 6).
const SLUG = /^[a-z0-9]+(-[a-z0-9]+)*$/;
// Pictures the site shows as images, a share or mood image among them.
const PICTURE_TYPES = { png: "image/png", jpg: "image/jpeg", jpeg: "image/jpeg", webp: "image/webp" };
// And drawings: an .svg the site writes into the post's page, in its colors.
const IMAGE_TYPES = { ...PICTURE_TYPES, svg: "image/svg+xml" };
const IMAGE_MAX = 5 * 1024 * 1024;
const DRAWING_MAX = 512 * 1024;
// The front matter a post has; anything else a note carries (Obsidian's
// aliases, tags, cssclasses, and the `kind` older notes have: every post
// is of the site's kind news) stays in the vault.
const FIELDS = ["title", "description", "share_image", "mood_image", "draft"];

class NewsError extends Error {}
class StaleCache extends NewsError {}

// "Hello, Falcon" -> "hello-falcon"; accents folded rather than dropped.
function slugify(name) {
  return String(name)
    .normalize("NFKD")
    .replace(/[̀-ͯ]/g, "")
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, "-")
    .replace(/^-+|-+$/g, "");
}

// The sites a post is published on, by the name of their folder in the
// news folder: a note in News/ is tinyactors.dev's, one in News/tinyscript/
// tinyscript.tinyactors.dev's. The server's list is lib/news/post.mjs's
// SITES (test/prepare.test.mjs checks they agree). A post's key is its slug
// on tinyactors.dev and <site>.<slug> on another site.
const SITES = { tinyactors: "https://tinyactors.dev", tinyscript: "https://tinyscript.tinyactors.dev" };
const DEFAULT_SITE = "tinyactors";

/** The site of a note at `path` in the news folder `folder`: its first folder's, if that names a site. */
function siteOf(path, folder) {
  const root = String(folder).replace(/^\/+|\/+$/g, "");
  const rest = String(path).startsWith(`${root}/`) ? String(path).slice(root.length + 1) : "";
  const first = rest.includes("/") ? rest.split("/")[0] : "";
  return first !== DEFAULT_SITE && Object.prototype.hasOwnProperty.call(SITES, first) ? first : DEFAULT_SITE;
}
function keyOf(site, slug) { return site === DEFAULT_SITE ? slug : `${site}.${slug}`; }
function parseKey(key) {
  const at = String(key).indexOf(".");
  return at < 0 ? { site: DEFAULT_SITE, slug: String(key) } : { site: String(key).slice(0, at), slug: String(key).slice(at + 1) };
}
/** A post's page; `origin` replaces tinyactors.dev's (the plugin's setting). */
function postURL(key, origin = SITES[DEFAULT_SITE]) {
  const { site, slug } = parseKey(key);
  const base = site === DEFAULT_SITE ? origin : SITES[site] || origin;
  return `${String(base).replace(/\/+$/, "")}/news/${slug}/`;
}
/** The folder of a site's notes in the news folder. */
function siteFolder(folder, site) {
  const root = String(folder).replace(/^\/+|\/+$/g, "");
  return site === DEFAULT_SITE ? root : `${root}/${site}`;
}

function slugOf(file, frontmatter) {
  return frontmatter && frontmatter.slug ? String(frontmatter.slug) : slugify(file.basename);
}

// The name an image is stored under on the site: its file name made safe
// for a URL, so "Pasted image 2026.PNG" is "pasted-image-2026.png", and
// "photo.jpeg" stays a jpeg.
function imageName(file) {
  const ext = String(file.extension).toLowerCase();
  return `${slugify(file.basename) || "image"}.${ext}`;
}

const SIZE = /^\d+(x\d+)?$/;

// The alt text written with an embed: ![[a.png|A cat]], ![A cat](a.png).
// Obsidian's size syntax, ![[a.png|300]], is not a description.
function altOf(embed) {
  const original = embed.original;
  if (original.startsWith("![[")) {
    if (!original.includes("|")) return "";
    const alias = original.slice(original.indexOf("|") + 1, -2).trim();
    return SIZE.test(alias) ? "" : alias;
  }
  const match = /^!\[([^\]]*)\]/.exec(original);
  return match ? match[1].trim() : "";
}

function labelOf(link) {
  if (link.original.startsWith("[[")) return link.displayText || link.link;
  const match = /^\[([^\]]*)\]/.exec(link.original);
  return match ? match[1] : link.displayText || link.link;
}

const EXTERNAL = /^[a-z][a-z0-9+.-]*:/i;
const FRONT_MATTER = /^---[ \t]*\r?\n([\s\S]*?)\r?\n?---[ \t]*(?:\r?\n|$)/;

// Dates come back from YAML as Date objects; the server wants YYYY-MM-DD.
function plainDates(frontmatter) {
  const out = {};
  for (const [key, value] of Object.entries(frontmatter)) out[key] = value instanceof Date ? value.toISOString().slice(0, 10) : value;
  return out;
}

// Markdown's escapes for the text of an image's alt and a link's label.
const bracketed = (text) => String(text).replace(/([\\\[\]])/g, "\\$1");

/**
 * A note as the server takes it: the Markdown rewritten for the site and
 * the images to send first. The note itself is never modified.
 *
 *   ![[assets/Cat photo.png|A cat]]  -> ![A cat](cat-photo.png)
 *   ![A cat](assets/cat.png)         -> ![A cat](cat.png)
 *   [[Hello, Falcon]] (a news note)  -> [Hello, Falcon](/news/hello-falcon/)
 *   [[Some other note]]              -> Some other note   (the site has no such page)
 *   share_image: "[[cat.png]]"       -> share_image: cat.png
 *   mood_image: "[[forest.jpg]]"     -> mood_image: forest.jpg   (sent with the images, shown behind the post)
 *
 * Every problem is found before anything is sent, and reported at once.
 *
 *   note     { file, text, cache }: the TFile, its text, metadataCache.getFileCache(file)
 *   resolve  (link, sourcePath) -> TFile | null
 *   parse    YAML -> object;  dump  object -> YAML
 *   isNews   (TFile) -> whether a note is a news post (its folder)
 *   slugFor  (TFile) -> a news note's key: its slug, <site>.<slug> on another site
 *   siteOf   (TFile) -> the site a note is published on (its folder)
 *
 * The answer's `slug` is the post's key. A link to a news note of the same
 * site is its path; to one of another site, its whole URL.
 */
function prepare(note, { resolve, parse, dump, isNews = () => false, slugFor = (f) => slugify(f.basename), siteOf: siteOfFile = () => DEFAULT_SITE }) {
  const { file, text, cache } = note;
  const problems = [];
  const lineOf = (offset) => text.slice(0, offset).split("\n").length;

  const fm = FRONT_MATTER.exec(text);
  const bodyStart = fm ? fm[0].length : 0;
  const cachedEnd = cache.frontmatterPosition ? cache.frontmatterPosition.end.offset : 0;
  const closes = fm ? [fm[0].replace(/[ \t]*\r?\n?$/, "").length, fm[0].length] : [0, 0];
  if (cachedEnd < closes[0] || cachedEnd > closes[1]) throw new StaleCache("the note changed while it was being read; try again in a moment");
  const front = fm ? plainDates(parse(fm[1]) || {}) : {};

  const slug = slugOf(file, front);
  if (!SLUG.test(slug)) problems.push(`"${slug}" is not a usable slug: set \`slug:\` to lowercase letters, digits and dashes`);
  if (front.draft !== undefined && front.draft !== null && typeof front.draft !== "boolean") problems.push("draft is true or false");

  // -- images, by the name the site stores them under
  const images = new Map(); // name -> { name, file, contentType, size }
  const attach = (target, what, line) => {
    const ext = String(target.extension).toLowerCase();
    if (!IMAGE_TYPES[ext]) {
      problems.push(`line ${line}: ${what} "${target.path}" is not an image the site shows (png, jpeg, webp or svg)`);
      return null;
    }
    if (ext === "svg" && target.stat && target.stat.size > DRAWING_MAX) {
      problems.push(`line ${line}: ${what} "${target.path}" is ${Math.ceil(target.stat.size / 1024)} KB; a drawing is at most 512 KB`);
      return null;
    }
    if (target.stat && target.stat.size > IMAGE_MAX) {
      problems.push(`line ${line}: ${what} "${target.path}" is ${(target.stat.size / 1048576).toFixed(1)} MB; the site takes at most 5 MB`);
      return null;
    }
    const name = imageName(target);
    const existing = images.get(name);
    if (existing && existing.file.path !== target.path) {
      problems.push(`line ${line}: "${existing.file.path}" and "${target.path}" are both stored as ${name}; rename one`);
      return null;
    }
    images.set(name, { name, file: target, contentType: IMAGE_TYPES[ext], size: target.stat && Number.isFinite(target.stat.size) ? target.stat.size : null });
    return name;
  };

  // -- the body, rewritten from the end backwards so offsets stay valid
  const edits = [];
  const edit = (ref, replacement) => {
    const start = ref.position.start.offset;
    const end = ref.position.end.offset;
    if (start < bodyStart) return;
    if (text.slice(start, end) !== ref.original) throw new StaleCache("the note changed while it was being read; try again in a moment");
    if (replacement !== ref.original) edits.push({ start, end, replacement });
  };

  for (const embed of cache.embeds || []) {
    const line = lineOf(embed.position.start.offset);
    if (embed.position.start.offset < bodyStart) continue;
    if (EXTERNAL.test(embed.link)) {
      problems.push(`line ${line}: "${embed.link}" is not in the vault; a post shows only its own images, so save it into the vault first`);
      continue;
    }
    const target = resolve(embed.link.split("#")[0], file.path);
    if (!target) {
      problems.push(`line ${line}: cannot find the embedded file "${embed.link}"`);
      continue;
    }
    const name = attach(target, "the embedded file", line);
    if (!name) continue;
    const alt = altOf(embed);
    if (!alt) {
      problems.push(`line ${line}: ${name} has no alt text: write it after a bar, ![[${embed.link}|what it shows]]`);
      continue;
    }
    edit(embed, `![${bracketed(alt)}](${name})`);
  }

  for (const link of cache.links || []) {
    if (EXTERNAL.test(link.link)) continue;
    const path = link.link.split("#")[0];
    if (!path) continue; // [[#Heading]]: within this note
    const target = resolve(path, file.path);
    if (!target || target.extension !== "md") continue;
    const label = labelOf(link);
    if (!isNews(target)) { edit(link, label); continue; }
    const linked = parseKey(slugFor(target));
    edit(link, `[${bracketed(label)}](${linked.site === siteOfFile(file) ? `/news/${linked.slug}/` : postURL(slugFor(target))})`);
  }

  // The images the front matter names: the share card's, and the mood image drawn behind the post.
  for (const [key, what] of [["share_image", "the share image"], ["mood_image", "the mood image"]]) {
    if (typeof front[key] !== "string" || !front[key].trim()) continue;
    const ref = front[key].trim().replace(/^\[\[|\]\]$/g, "").split("|")[0];
    const target = EXTERNAL.test(ref) ? null : resolve(ref, file.path);
    if (!target) problems.push(`${key}: cannot find "${ref}" in the vault`);
    else {
      const name = attach(target, what, 1);
      if (name) front[key] = name;
    }
  }

  let body = text.slice(bodyStart);
  for (const { start, end, replacement } of edits.sort((a, b) => b.start - a.start))
    body = body.slice(0, start - bodyStart) + replacement + body.slice(end - bodyStart);
  // The lines dropped from the top of the body, so a line the server names
  // in the Markdown it got can be found in the note (`lines`, below). The
  // edits above stay within their lines: an embed or a link is one line.
  let dropped = 0;
  const drop = (match) => {
    if (!match) return;
    dropped += match[0].split("\n").length - 1;
    body = body.slice(match[0].length);
  };
  drop(/^\s*\n/.exec(body));

  // A leading "# Title" is the post's title when the front matter has none;
  // the site's sections are ## headings.
  const heading = /^#[ \t]+(.+?)[ \t]*(?:\r?\n|$)/.exec(body);
  if (heading) {
    if (!front.title) front.title = heading[1];
    drop(heading);
    drop(/^\s*\n/.exec(body));
  }
  if (!front.title) front.title = file.basename;
  if (typeof front.description !== "string" || !front.description.trim())
    problems.push("description: a post needs one, a sentence or two: the news list, the feed and the share card show it");

  if (problems.length) throw new NewsError(problems.join("\n"));

  const out = {};
  for (const key of FIELDS) if (front[key] !== undefined && front[key] !== null) out[key] = front[key];
  const head = `---\n${dump(out).trimEnd()}\n---\n\n`;
  const markdown = head + body;
  // The body's first line in the Markdown sent, and in the note.
  const lines = { markdown: head.split("\n").length, note: lineOf(bodyStart) + dropped };
  return { slug: keyOf(siteOfFile(file), slug), markdown, images: [...images.values()], lines };
}

// -- importing the site into a vault ----------------------------------------

const MARKDOWN_IMAGE = /!\[((?:\\.|[^\]\\])*)\]\(([^)\s]+)\)/g;
const CODE = /(^```[\s\S]*?^```|`[^`\n]*`)/m;

function outsideCode(text, fn) {
  return text
    .split(new RegExp(CODE.source, "gm"))
    .map((part, i) => (i % 2 === 1 ? part : fn(part)))
    .join("");
}

// What a file may not be called, on any of the systems a vault syncs to.
function fileName(title) {
  return String(title).replace(/[\\/:*?"<>|#^[\]]+/g, " ").replace(/\s+/g, " ").trim().slice(0, 120) || "Untitled";
}

/**
 * The site's posts as notes: the inverse of prepare().
 *
 *   entries   [{ slug, markdown, images: [{ name, url }] }], `slug` the post's key
 *   folder    the news folder: a post goes in its site's folder in it
 *             (siteFolder), its images in <that>/attachments/<slug>/
 *   existing  (slug, path) -> true when the vault has the post already
 *
 * Every note gets its slug in the front matter, so renaming it later still
 * publishes to the same post; images are embedded by their vault path.
 */
function planImport(entries, { folder, existing, parse, dump }) {
  const root = String(folder).replace(/^\/+|\/+$/g, "");
  const taken = new Set();
  const plan = { create: [], skipped: [] };
  for (const post of entries) {
    const { site, slug } = parseKey(post.slug);
    const home = siteFolder(root, site);
    const match = /^---[ \t]*\r?\n([\s\S]*?)\r?\n---[ \t]*\r?\n?/.exec(post.markdown);
    const front = match ? plainDates(parse(match[1]) || {}) : {};
    const body = match ? post.markdown.slice(match[0].length) : post.markdown;
    let basename = fileName(front.title || slug);
    if (taken.has(`${home}/${basename}`.toLowerCase())) basename = `${basename} (${slug})`;
    taken.add(`${home}/${basename}`.toLowerCase());
    const path = `${home}/${basename}.md`;
    if (existing(post.slug, path)) {
      plan.skipped.push(post.slug);
      continue;
    }
    const dir = `${home}/attachments/${slug}`;
    const names = new Set((post.images || []).map((image) => image.name));
    const rewritten = outsideCode(body, (prose) =>
      prose.replace(MARKDOWN_IMAGE, (whole, alt, target) =>
        names.has(target) ? `![[${dir}/${target}|${alt.replace(/\\([\\\[\]])/g, "$1")}]]` : whole
      )
    );
    const frontmatter = { slug, ...front };
    for (const key of ["share_image", "mood_image"])
      if (typeof frontmatter[key] === "string" && names.has(frontmatter[key])) frontmatter[key] = `[[${dir}/${frontmatter[key]}]]`;
    plan.create.push({
      slug: post.slug,
      path,
      content: `---\n${dump(frontmatter).trimEnd()}\n---\n\n${rewritten.replace(/^\r?\n/, "")}`,
      images: (post.images || []).map((image) => ({ url: image.url, path: `${dir}/${image.name}` }))
    });
  }
  return plan;
}

// -- a new post -------------------------------------------------------------

/**
 * The note a new post starts as, every field the site asks for already
 * there, or the problems with what was entered. The slug is written down,
 * so renaming the note later still publishes to the same post; a new post
 * is a draft until its box is unticked.
 */
function newPostNote({ title, description }, dump) {
  title = String(title || "").trim();
  description = String(description || "").trim();
  const problems = [];
  if (!title) problems.push("A post needs a title.");
  if (!description) problems.push("A post needs a description: the news list, the feed and the share card show it.");
  const slug = slugify(title);
  if (title && !SLUG.test(slug)) problems.push(`"${title}" has no letters or digits to make an address from.`);
  if (problems.length) return { problems };
  const front = { title, description, slug, draft: true };
  return { problems: [], slug, fileName: `${fileName(title)}.md`, content: `---\n${dump(front).trimEnd()}\n---\n\n` };
}

// -- the news API -------------------------------------------------------------

// Why a request never got an answer, in words.
function unreachable(error) {
  const message = String((error && error.message) || error);
  if (/SSLHandshake|CertPathValidator|Trust anchor|certificate|ERR_CERT/i.test(message))
    return "this network answered with a certificate the device does not trust: usually a Wi-Fi sign-in page, or a network that inspects traffic";
  return message;
}

function parseJSON(text) {
  try {
    return text ? JSON.parse(text) : null;
  } catch (_) {
    return null;
  }
}

/**
 * The news API (ADR 0023, decision 6) over `request`, which behaves like
 * Obsidian's HTTP request function with throw: false ({url, method, body, contentType,
 * headers} -> {status, text, arrayBuffer}).
 *
 *   token()    the access token now, or "" when signed out
 *   refresh()  a fresh token was asked for after a 401: resolves true when
 *              there is one to try again with (the login actor decides)
 *
 * `send` answers every status as {status, body}, for the publication actor,
 * whose chart decides what each means; `call` throws a NewsError for
 * anything but success, for the commands. An option `traceparent` goes as
 * the W3C header, so the server's actors join the sending step's trace.
 */
function client({ server, request, token, refresh = async () => false }) {
  const base = String(server).replace(/\/+$/, "");
  const once = async (method, path, { body, contentType, accept, traceparent } = {}) => {
    const response = await request({
      url: base + path,
      method,
      body,
      contentType,
      headers: { ...(token() ? { Authorization: `Bearer ${token()}` } : {}), ...(accept ? { Accept: accept } : {}), ...(traceparent ? { traceparent } : {}) },
      throw: false
    });
    return response;
  };
  // A 401 with a token: the token expired or was revoked. The login actor
  // refreshes it (one refresh at a time: the server revokes a grant whose
  // old refresh token is used twice), and the request goes once more.
  const signed = async (method, path, options) => {
    const hadToken = !!token();
    let response = await once(method, path, options);
    if (response.status === 401 && hadToken && (await refresh())) response = await once(method, path, options);
    return response;
  };
  const send = async (method, path, options) => {
    const response = await signed(method, path, options);
    return { status: response.status, body: parseJSON(response.text), text: response.text, arrayBuffer: response.arrayBuffer };
  };
  const call = async (method, path, options = {}) => {
    let response;
    try {
      response = await signed(method, path, options);
    } catch (error) {
      throw new NewsError(`could not reach ${base}: ${unreachable(error)}`);
    }
    const json = parseJSON(response.text);
    if (response.status === 401) throw Object.assign(new NewsError("not signed in: run \"Sign in\" first"), { status: 401 });
    if (response.status >= 300) {
      const why = (json && (json.message || json.error_description || json.error)) || `HTTP ${response.status}`;
      throw Object.assign(new NewsError(why), { status: response.status, body: json });
    }
    return options.accept && !/json/.test(options.accept) ? response.text : json;
  };
  const news = (slug) => `/api/news/${encodeURIComponent(slug)}`;
  return {
    base,
    send,
    call,
    news,
    list: async () => {
      const answer = await call("GET", "/api/news");
      return Array.isArray(answer) ? answer : (answer && (answer.posts || answer.news)) || [];
    },
    get: (slug) => call("GET", news(slug)),
    preview: (slug) => call("GET", `${news(slug)}/preview`),
    save: (slug, markdown) => call("PUT", news(slug), { body: markdown, contentType: "text/markdown; charset=utf-8" }),
    // One image of prepare()'s ({name, contentType}) and its bytes, in
    // pieces (uploadImage), with onProgress(sent, total) after each; the
    // server keeps it by its hash, so sending it again changes nothing.
    image: async (slug, image, bytes, { onProgress } = {}) => {
      let answer;
      try {
        answer = await uploadImage({ send, news }, slug, image, bytes, { onProgress });
      } catch (error) {
        throw new NewsError(`could not reach ${base}: ${unreachable(error)}`);
      }
      if (answer.status === 401) throw Object.assign(new NewsError("not signed in: run \"Sign in\" first"), { status: 401 });
      if (answer.status >= 300) {
        const json = answer.body;
        const why = (json && (json.reason || json.message || json.error)) || `HTTP ${answer.status}`;
        throw Object.assign(new NewsError(why), { status: answer.status, body: json });
      }
      return answer.body;
    },
    unpublish: (slug) => call("DELETE", news(slug))
  };
}

// An image goes in pieces of this many bytes, each its own request: a
// link that loses a long request (a phone on a plane's Wi-Fi) still gets
// each piece through, a lost one costs only itself, and each answer says
// the upload is moving.
const PIECE_BYTES = 64 * 1024;

const hex = (buffer) => [...new Uint8Array(buffer)].map((b) => b.toString(16).padStart(2, "0")).join("");

/**
 * One image's bytes to the news API, in pieces, over `send` (the client's:
 * (method, path, options) -> {status, body}). It opens the image's signed
 * slot (POST .../images/:name {type, size, sha256}), which answers how many
 * of its bytes the server holds already, and sends the rest from there,
 * PIECE_BYTES at a time (PUT <slot>&offset=N). A 409 says where the
 * server's bytes end: it goes on from there. A slot that expired on the way
 * (403: 15 minutes, which a slow image can outlast) is opened again when
 * pieces went through since it was opened. Resolves with the server's last answer:
 * the image saved (2xx), or the one that stopped it; rejects when nothing
 * answered.
 *
 *   onProgress(sent, total)  after the slot and after every piece the
 *                            server took
 *   current()                false once a newer attempt at this image took
 *                            over: this one sends nothing more and
 *                            resolves with null
 */
async function uploadImage({ send, news }, slug, image, bytes, { onProgress = () => {}, current = () => true } = {}) {
  const data = bytes instanceof ArrayBuffer ? new Uint8Array(bytes) : new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const total = data.byteLength;
  const sha256 = hex(await crypto.subtle.digest("SHA-256", data));
  const open = async () => {
    const answer = await send("POST", `${news(slug)}/images/${encodeURIComponent(image.name)}`, {
      body: JSON.stringify({ type: image.contentType, size: total, sha256 }),
      contentType: "application/json"
    });
    if (answer.status < 200 || answer.status >= 300 || !answer.body || !answer.body.uploadURL) return { answer };
    const url = new URL(answer.body.uploadURL);
    return { path: url.pathname + url.search, received: answer.body.received };
  };
  const within = (n) => (Number.isInteger(n) && n >= 0 && n <= total ? n : null);
  let slot = await open();
  if (!current()) return null;
  if (slot.answer) return slot.answer;
  let offset = within(slot.received) ?? 0;
  let moved = false; // a piece went through since the slot was opened
  let refused = 0; // 409s in a row
  for (;;) {
    if (!current()) return null;
    onProgress(offset, total);
    const end = Math.min(offset + PIECE_BYTES, total);
    const answer = await send("PUT", `${slot.path}&offset=${offset}`, { body: data.slice(offset, end).buffer, contentType: image.contentType });
    if (!current()) return null;
    const received = within(answer.body && answer.body.received);
    if (answer.status >= 200 && answer.status < 300 && answer.body && answer.body.answer === "upload.received" && received !== null && received > offset) {
      [offset, moved, refused] = [received, true, 0];
      continue;
    }
    // where the server's bytes end, if not where this piece began; a
    // server that keeps saying so without taking any is given up on
    const stuck = answer.status === 409 || (answer.body && answer.body.answer === "upload.received");
    if (stuck && received !== null && ++refused <= 3) {
      offset = received;
      continue;
    }
    if (stuck && answer.status < 300) return { status: 0, body: { reason: "the server took none of the image's bytes" } };
    if (answer.status === 403 && moved) {
      slot = await open();
      if (!current()) return null;
      if (slot.answer) return slot.answer;
      [offset, moved] = [within(slot.received) ?? 0, false];
      continue;
    }
    if (answer.status >= 200 && answer.status < 300) onProgress(total, total);
    return answer;
  }
}

/** The Markdown of a post the API answered with: a string, or a field of an object. */
function markdownOf(post) {
  if (typeof post === "string") return post;
  return (post && (post.markdown || post.draft || post.text)) || "";
}

/** The images of a post the API answered with, each with a URL to fetch it from. */
function imagesOf(post, { site, slug }) {
  const list = (post && post.images) || [];
  const page = postURL(slug, site); // .../news/<slug>/
  const base = page.slice(0, page.indexOf("/news/")), own = parseKey(slug).slug;
  return list.map((image) => {
    const name = typeof image === "string" ? image : image.name;
    const url = (image && image.url) || `${base}/assets/images/news/${own}/${encodeURIComponent(name)}`;
    return { name, url };
  });
}

module.exports = {
  SLUG, SITES, DEFAULT_SITE, siteOf, keyOf, parseKey, postURL, siteFolder, IMAGE_TYPES, PICTURE_TYPES, PIECE_BYTES, NewsError, StaleCache,
  slugify, slugOf, imageName, prepare, planImport, newPostNote, fileName, client, uploadImage, markdownOf, imagesOf, parseJSON, unreachable
};
