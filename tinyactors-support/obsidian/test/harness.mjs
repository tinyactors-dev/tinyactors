// What the tests share: notes as Obsidian's metadata cache describes them,
// a vault that resolves links the way Obsidian does, just enough YAML, and
// a stand-in for the "obsidian" module (which only exists inside the app),
// so src/main.js loads under plain Node.
import { createRequire } from "node:module";
import Module from "node:module";

const require = createRequire(import.meta.url);

// A file as Obsidian's TFile has it.
export function tfile(path, size = 1000) {
  const name = path.split("/").pop();
  const dot = name.lastIndexOf(".");
  return { path, name, basename: dot > 0 ? name.slice(0, dot) : name, extension: dot > 0 ? name.slice(dot + 1) : "", stat: { size } };
}

// The metadata cache for a note: embeds and links with their exact text and
// offsets, outside code, and the front matter's extent.
export function cacheFor(text) {
  const cache = { embeds: [], links: [] };
  const fm = /^---\r?\n[\s\S]*?\r?\n---/.exec(text);
  if (fm) cache.frontmatterPosition = { start: { offset: 0 }, end: { offset: fm[0].length } };
  const code = [];
  for (const m of text.matchAll(/```[\s\S]*?```|`[^`\n]*`/g)) code.push([m.index, m.index + m[0].length]);
  const inCode = (i) => code.some(([a, b]) => i >= a && i < b);
  const pos = (m) => ({ start: { offset: m.index }, end: { offset: m.index + m[0].length } });
  const add = (list, m, link, displayText) => {
    if (inCode(m.index) || (fm && m.index < fm[0].length)) return;
    list.push({ link, original: m[0], displayText, position: pos(m) });
  };
  for (const m of text.matchAll(/!\[\[([^\]|]+)(?:\|([^\]]*))?\]\]/g)) add(cache.embeds, m, m[1], m[2] ?? m[1]);
  for (const m of text.matchAll(/!\[([^\]]*)\]\(([^)]+)\)/g)) add(cache.embeds, m, decodeURI(m[2]), m[1]);
  for (const m of text.matchAll(/(?<!!)\[\[([^\]|]+)(?:\|([^\]]*))?\]\]/g)) add(cache.links, m, m[1], m[2] ?? m[1]);
  for (const m of text.matchAll(/(?<![!\]])\[([^\]]+)\]\(([^)]+\.md)\)/g)) add(cache.links, m, decodeURI(m[2]), m[1]);
  return cache;
}

// Scalars, [a, b] lists, booleans, numbers and dates (as Date, as a real
// parser gives them).
export function parse(yaml) {
  const out = {};
  for (const line of yaml.split(/\r?\n/)) {
    const m = /^([\w-]+):\s*(.*)$/.exec(line);
    if (!m) continue;
    let v = m[2].trim();
    if (/^\[.*\]$/.test(v)) v = v.slice(1, -1).split(",").map((s) => s.trim()).filter(Boolean);
    else if (/^\d{4}-\d{2}-\d{2}$/.test(v)) v = new Date(v + "T00:00:00Z");
    else if (v === "true" || v === "false") v = v === "true";
    else if (/^-?\d+$/.test(v)) v = Number(v);
    else if (/^".*"$/.test(v)) v = JSON.parse(v);
    else v = v.replace(/^'|'$/g, "");
    out[m[1]] = v;
  }
  return out;
}

// JSON is YAML; good enough to check what goes out without a YAML library.
export const dump = (obj) => Object.entries(obj).map(([k, v]) => `${k}: ${JSON.stringify(v)}`).join("\n") + "\n";

// Obsidian's resolution: an exact path, a path without ".md", or a file name.
export function vault(paths) {
  const files = new Map(paths.map((p) => (typeof p === "string" ? [p, tfile(p)] : [p.path, p])));
  const resolve = (link) => {
    for (const candidate of [link, `${link}.md`]) if (files.has(candidate)) return files.get(candidate);
    return [...files.values()].find((f) => f.name === link || f.basename === link || f.path.endsWith("/" + link)) || null;
  };
  return { files, resolve };
}

// src/main.js under Node: every class the plugin extends is a stub.
export function loadPlugin() {
  class Stub {}
  const fake = {
    Plugin: Stub, PluginSettingTab: Stub, Modal: Stub, Setting: Stub, Notice: Stub, SuggestModal: Stub,
    FuzzySuggestModal: Stub, ItemView: Stub, SecretComponent: Stub, TFile: Stub,
    requestUrl: null, parseYaml: parse, stringifyYaml: dump, debounce: (fn) => fn
  };
  const load = Module._load;
  Module._load = function (request, ...rest) {
    return request === "obsidian" ? fake : load.call(this, request, ...rest);
  };
  try {
    return require("../src/main.js");
  } finally {
    Module._load = load;
  }
}
