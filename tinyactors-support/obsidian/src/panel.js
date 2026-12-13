"use strict";

// What the news panel shows for a note, with no Obsidian in it: the post as
// the server reports it (GET /api/news/:slug), the publication actor's last
// word (its progress notifications, src/publications.js), and the last
// problems, each with the note's line to jump to. main.js renders the model
// and runs the commands its buttons name; test/panel.test.mjs checks it
// under plain Node.

const { postURL } = require("./core.js");

// The server's states (lib/tools.mjs, NEWS_STATES), in words.
const SERVER = {
  draft: "draft",
  publishing: "publishing: the website is being built and deployed",
  published: "published",
  failed: "failed",
  unpublishing: "unpublishing: the website is being built and deployed without it"
};

// The states the server leaves by itself: read again until it has.
const MOVING = new Set(["publishing", "unpublishing"]);

/**
 * The line of the note a line of the Markdown sent corresponds to.
 * `lines` is prepare()'s: the body's first line in the Markdown and in the
 * note. A line of the front matter is the note's front matter, at its top;
 * 0 (the post as a whole) or no line is null, and so is everything when
 * there is no map.
 */
function noteLine(lines, line) {
  const n = Number(line);
  if (!lines || !Number.isInteger(n) || n < 1) return null;
  if (n < lines.markdown) return 1;
  return n - lines.markdown + lines.note;
}

const LINE = /^line (\d+): ([\s\S]*)$/;

/**
 * Problems as rows: `{ line, message }`, line null when there is none to go
 * to. An item is a string, "line 7: a heading of more than 8 words" or a
 * line of its own, or the server's `{ line, message }`. `toNote` turns the
 * item's line into the note's (identity for the plugin's own problems,
 * which name the note's lines already; noteLine for the server's).
 */
function problemRows(items, toNote = (line) => line) {
  const rows = [];
  for (const item of items || []) {
    let line = null;
    let message;
    if (typeof item === "string") {
      const match = LINE.exec(item.trim());
      if (match) [line, message] = [Number(match[1]), match[2]];
      else message = item.trim();
    } else if (item && typeof item === "object") {
      line = item.line ? Number(item.line) : null;
      message = String(item.message || "");
    } else continue;
    if (!message) continue;
    const at = line ? toNote(line) : null;
    rows.push({ line: Number.isInteger(at) && at > 0 ? at : null, message });
  }
  return rows;
}

// Each row once, in the order first seen.
function unique(rows) {
  const seen = new Set();
  return rows.filter((row) => {
    const key = `${row.line}\u0000${row.message}`;
    if (seen.has(key)) return false;
    seen.add(key);
    return true;
  });
}

// An image's size as a person reads it: "3.4 MB", "512 KB".
function sizeText(bytes) {
  if (bytes === null || bytes === undefined) return null;
  const n = Number(bytes);
  if (!Number.isFinite(n) || n < 0) return null;
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(1)} MB`;
  return `${Math.max(1, Math.round(n / 1024))} KB`;
}

/** "uploading 1000041456.jpg (1/2, 3.4 MB)": an image on its way, by name, place and size. */
function uploadLabel({ name, index, count, bytes }) {
  const size = sizeText(bytes);
  return `uploading ${name} (${index}/${count}${size ? `, ${size}` : ""})`;
}

// Bytes as a person reads them beside a total: "120 of 387 KB", "1.2 of 3.4 MB".
function partText(sent, total) {
  if (total >= 1024 * 1024) return `${(sent / (1024 * 1024)).toFixed(1)} of ${(total / (1024 * 1024)).toFixed(1)} MB`;
  return `${Math.round(sent / 1024)} of ${Math.max(1, Math.round(total / 1024))} KB`;
}

/**
 * The progress bar of an image on its way: { value, max, text }, text
 * "1000041456.jpg (1/2) 120 of 387 KB"; null when its size is not known.
 * `sent` is what the server holds of it (0 before the first piece).
 */
function uploadProgress({ name, index, count, sent, total, bytes }) {
  const max = Number(total ?? bytes);
  if (!Number.isFinite(max) || max <= 0) return null;
  const value = Math.min(Math.max(Number(sent) || 0, 0), max);
  return { value, max, text: `${name} (${index}/${count}) ${partText(value, max)}` };
}

// What the plugin does before the actor runs (publishNote's phases), in
// the order it does them.
const PHASES = {
  preparing: "preparing the note",
  signing: "checking the sign-in",
  reading: "reading the note",
  starting: "starting the publisher (the first time on this device takes a moment)",
  remembering: "writing down the publication, so it survives a restart"
};

/** The progress bar of the publication's image on its way, or null (charts/publication.scxml's `uploading` and `sending`). */
function localProgress(local) {
  const data = (local && local.data) || {};
  if (!local || (local.event !== "sending" && local.event !== "uploading") || data.step !== "images" || !data.name || !Number.isInteger(data.index) || !data.count)
    return null;
  return uploadProgress({ name: data.name, index: data.index + 1, count: data.count, sent: data.sent, total: data.total, bytes: data.bytes });
}

/**
 * The actor's last progress notification (charts/publication.scxml's
 * `progress` sends, with the image's name and size src/publications.js
 * adds), in words; `phase` is the plugin's own, before the actor runs.
 */
function localLabel(local) {
  if (!local) return null;
  if (local.phase) return PHASES[local.phase] || PHASES.preparing;
  const data = local.data || {};
  const attempt = data.attempt > 1 ? ` (attempt ${data.attempt})` : "";
  if (local.event === "sending" || local.event === "uploading") {
    if (data.step === "images" && data.name && Number.isInteger(data.index) && data.count)
      return `${uploadLabel({ name: data.name, index: data.index + 1, count: data.count, bytes: data.bytes })}${attempt}`;
    if (data.step === "images") return `uploading ${data.what}${attempt}`;
    if (data.step === "draft") return `saving the draft${attempt}`;
    if (data.step === "publish") return `asking the server to publish${attempt}`;
    if (data.step === "watching") return `reading the post's state${attempt}`;
    return `sending ${data.what || "a request"}${attempt}`;
  }
  if (local.event === "waiting")
    return `could not send ${data.what}: ${data.why}; trying again in ${data.seconds} s, or as soon as the device is back online`;
  if (local.event === "building" && data.waiting)
    return `waiting on the website: ${(data.waiting.problem && data.waiting.problem.message) || "its build is still running"}; the server keeps trying`;
  if (local.event === "building") return `watching the website build${data.watches > 1 ? ` (check ${data.watches})` : ""}`;
  return "publishing";
}

// A problem of the server's draft that a publication on its way settles:
// it uploads every image before it saves the draft.
const UNUPLOADED = /\bis not uploaded$/;
const settledByPublish = (row) => UNUPLOADED.test(row.message);

/**
 * The panel's model.
 *
 *   file      { path, name } of the note, or null when none is open
 *   isNews    whether the note is in the news folder
 *   folder    the news folder, for the empty state
 *   signedIn  whether the login actor has a token
 *   slug      the note's slug
 *   site      where posts are read, for a link the server did not give
 *   server    { post } the server's post, { missing: true } for a 404,
 *             { error } when it could not be asked, or null before it was
 *   local     the publication in flight: { phase } or { event, data }, or null
 *   last      the last publish of this note from here: { outcome, message,
 *             problems, lines, at }, outcome "failed", "published",
 *             "cancelled", "stopped-watching" (Stop after the publish
 *             was sent) or "refused" (the note's own problems)
 *   lines     prepare()'s map for the note as it is now, or null
 *   preview   the share preview last fetched, or null for the post's own
 *   draft     the last save as you type that did not go through: { problems }
 *             (the note's own, prepare()'s, naming the note's lines) or
 *             { error }; null when it went through or none was made
 *   uploading the image a save as you type is sending: { name, index (from
 *             1), count, bytes, and once the server answered, sent and
 *             total }, or null
 *   settling  whether images are on their way (a publication, a save as you
 *             type) or the post was not read again since: the server's
 *             "… is not uploaded" problems are then left out
 */
function panelModel({ file, isNews, folder, signedIn, slug, site, server, local, last, lines, preview, draft, uploading, settling }) {
  if (!file) return { kind: "empty", message: "Open a news note to see its post here." };
  if (!isNews) return { kind: "empty", message: `${file.name} is not a news note: news notes live in ${folder}/.` };

  const post = server && server.post;
  const state = post ? post.state : null;
  const model = { kind: "post", slug, signedIn, title: file.name };

  if (!signedIn) model.server = { state: null, label: "signed out: sign in to see the post's state and publish it" };
  else if (!server) model.server = { state: null, label: "asking the server…" };
  else if (server.missing) model.server = { state: null, label: "not on the server yet" };
  else if (server.error) model.server = { state: null, label: `could not ask the server: ${server.error}`, error: true };
  else {
    let label = SERVER[state] || String(state);
    if (state === "failed" && post.failure && post.failure.stage) label = `failed at ${post.failure.stage}`;
    if (state === "published" && post.revision && post.publishedRevision && post.revision !== post.publishedRevision)
      label = "published; the draft on the server has changes the site does not";
    if (state === "draft" && post.publishedRevision) label = "draft; an earlier version is on the site";
    model.server = { state, label, updated: post.updated || null };
  }

  model.local = local ? { label: localLabel(local), retrying: local.event === "waiting", progress: localProgress(local) } : null;

  // The last problems: the note's own, as you type; this note's last
  // publish from here; then what the server says of its draft and of its
  // last build.
  const rows = [];
  if (draft && draft.problems) rows.push(...problemRows(draft.problems));
  if (last && (last.outcome === "failed" || last.outcome === "refused")) {
    const toNote = last.outcome === "refused" ? (line) => line : (line) => noteLine(last.lines, line);
    rows.push(...problemRows(last.problems, toNote));
    if (!rows.length && last.message) rows.push({ line: null, message: last.message });
  }
  if (post) {
    const toNote = (line) => noteLine(lines, line);
    const drafted = problemRows(post.problems, toNote);
    rows.push(...(settling || local || uploading ? drafted.filter((row) => !settledByPublish(row)) : drafted));
    if (state === "failed" && post.failure) rows.push(...problemRows(post.failure.problems, toNote));
  }
  model.problems = unique(rows);
  model.saveError = (draft && draft.error) || null;
  model.saving = uploading ? uploadLabel(uploading) : null;
  model.savingProgress = uploading ? uploadProgress(uploading) : null;
  model.outcome = last ? { outcome: last.outcome, message: last.message || null, at: last.at || null } : null;

  const onSite = !!post && (post.publishedRevision !== null && post.publishedRevision !== undefined);
  model.link = onSite ? post.url || postURL(slug, site) : null;
  model.preview = preview || (post && post.preview) || null;

  const moving = MOVING.has(state);
  model.poll = moving;
  model.actions = {
    signIn: !signedIn,
    publish: signedIn && !local && !moving,
    cancel: !!local,
    unpublish: signedIn && !local && !moving && (onSite || state === "failed"),
    preview: signedIn && !!post
  };
  return model;
}

/** The pointer a Notice gives for a failed publish: the panel holds the rest. */
function failureNotice(count, message) {
  if (count === 0) return `Not published: ${message}. See the news panel.`;
  return `Not published: ${count} problem${count === 1 ? "" : "s"}, see the news panel.`;
}

module.exports = { panelModel, problemRows, noteLine, localLabel, localProgress, uploadLabel, uploadProgress, sizeText, failureNotice, SERVER, PHASES };
