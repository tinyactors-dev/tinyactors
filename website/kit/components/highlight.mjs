// Syntax highlighting for the page's code: every <code data-language> in a
// <pre> but plain text (an output in Markdown, JSON or XML too: its source),
// highlighted with the vendored highlight.js (its browser ES modules: the core
// and the languages below, site.xml <vendor>).
// Also exports resolveLanguage, highlightText, highlightElement and highlightAll
// so custom elements such as <ta-source> and live exhibits share the exact same
// highlighter and design-system token palette (.hljs-*).
import hljs from '/vendor/highlight.js/es/core.min.js';
import bash from '/vendor/highlight.js/es/languages/bash.min.js';
import c from '/vendor/highlight.js/es/languages/c.min.js';
import javascript from '/vendor/highlight.js/es/languages/javascript.min.js';
import python from '/vendor/highlight.js/es/languages/python.min.js';
import typescript from '/vendor/highlight.js/es/languages/typescript.min.js';
import ini from '/vendor/highlight.js/es/languages/ini.min.js';
import xml from '/vendor/highlight.js/es/languages/xml.min.js';
import yaml from '/vendor/highlight.js/es/languages/yaml.min.js';
import json from '/vendor/highlight.js/es/languages/json.min.js';
import markdown from '/vendor/highlight.js/es/languages/markdown.min.js';

const LANGUAGE_ALIASES = {
  scxml: 'xml',
  xml: 'xml',
  xsl: 'xml',
  xslt: 'xml',
  xsd: 'xml',
  svg: 'xml',
  html: 'xml',
  json: 'json',
  jsonl: 'json',
  markdown: 'markdown',
  md: 'markdown',
  javascript: 'javascript',
  js: 'javascript',
  mjs: 'javascript',
  cjs: 'javascript',
  jsx: 'javascript',
  typescript: 'typescript',
  ts: 'typescript',
  mts: 'typescript',
  cts: 'typescript',
  tsx: 'typescript',
  python: 'python',
  py: 'python',
  c: 'c',
  h: 'c',
  shell: 'bash',
  sh: 'bash',
  bash: 'bash',
  zsh: 'bash',
  yaml: 'yaml',
  yml: 'yaml',
  toml: 'ini',
  ini: 'ini',
};

const REGISTERED = { bash, c, ini, javascript, json, markdown, python, typescript, xml, yaml };
for (const [name, language] of Object.entries(REGISTERED)) {
  if (!hljs.getLanguage(name)) hljs.registerLanguage(name, language);
}

/** Escapes HTML special characters for plain-text fallback. */
export function escapeHTML(text) {
  return String(text ?? '')
    .replaceAll('&', '&amp;')
    .replaceAll('<', '&lt;')
    .replaceAll('>', '&gt;');
}

/** Infers a registered highlight.js language name from an explicit tag or filename. */
export function resolveLanguage(language, filename = '') {
  const direct = String(language ?? '').trim().toLowerCase();
  if (direct === 'text' || direct === 'plain' || direct === 'plaintext') return null;
  if (direct && LANGUAGE_ALIASES[direct]) return LANGUAGE_ALIASES[direct];
  const ext = String(filename ?? '').trim().toLowerCase().match(/\.([a-z0-9]+)$/)?.[1];
  return ext ? (LANGUAGE_ALIASES[ext] ?? null) : null;
}

/** Highlights `source` and returns { html, language } using the vendored grammars. */
export function highlightText(source, language, filename = '') {
  const text = String(source ?? '');
  const resolved = resolveLanguage(language, filename);
  if (!resolved) return { html: escapeHTML(text), language: null };
  return {
    html: hljs.highlight(text, { language: resolved, ignoreIllegals: true }).value,
    language: resolved,
  };
}

/** Highlights a <code> element in place; safe to call on dynamically populated nodes. */
export function highlightElement(code, language = code?.dataset?.language, filename = '') {
  if (!code) return null;
  const resolved = resolveLanguage(language, filename);
  if (!resolved) return null;
  code.innerHTML = hljs.highlight(code.textContent ?? '', { language: resolved, ignoreIllegals: true }).value;
  code.classList.add('hljs');
  code.dataset.highlighted = 'true';
  return resolved;
}

/** Highlights every unhighlighted <pre><code data-language> inside `root`. */
export function highlightAll(root = document) {
  if (!root?.querySelectorAll) return;
  for (const code of root.querySelectorAll('pre code[data-language]')) {
    if (code.dataset.highlighted === 'true') continue;
    highlightElement(code);
  }
}

if (typeof document !== 'undefined') highlightAll(document);
