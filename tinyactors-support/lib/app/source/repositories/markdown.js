// A commit message as GitHub's Markdown: micromark with the GFM extension
// (CommonMark and GitHub Flavored Markdown, each tested against its
// specification: tables, task lists, strikethrough, autolinked URLs,
// footnotes). micromark escapes raw HTML and drops links of a protocol it
// does not allow (javascript:), so what it writes is safe to set as
// innerHTML. The app loads nothing, so an image becomes a link to it, and
// a link opens through the host (main.js).
//
// A message's last paragraph of `Key: value` lines is its trailers
// (Fixes-issue, Co-Authored-By), shown apart from the prose: when prose
// comes before it, or when every key has a hyphen, as git's trailers do (a
// body that is one "Why: ..." line is prose).
import { micromark } from 'micromark';
import { gfm, gfmHtml } from 'micromark-extension-gfm';

const OPTIONS = { extensions: [gfm()], htmlExtensions: [gfmHtml()] };
const TRAILER = /^[A-Za-z][\w-]*: \S/;
const HYPHENATED = /^\w+-[\w-]+:/;

export const esc = (value) => String(value ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);

export function parts(body) {
  const paragraphs = String(body ?? '').replace(/\r\n/g, '\n').trim().split(/\n\s*\n/);
  const last = paragraphs.at(-1)?.split('\n') ?? [];
  const isTrailers = last.length > 0 && last.every((line) => TRAILER.test(line)) && (paragraphs.length > 1 || last.every((line) => HYPHENATED.test(line)));
  const trailers = isTrailers ? last.map((line) => { const at = line.indexOf(': '); return [line.slice(0, at), line.slice(at + 2)]; }) : [];
  return { prose: (isTrailers ? paragraphs.slice(0, -1) : paragraphs).join('\n\n'), trailers };
}

// An image's source is not loaded: it is a link with the image's text.
const imagesAsLinks = (html) => html.replace(/<img src="([^"]*)" alt="([^"]*)"(?: title="[^"]*")? \/>/g,
  (_, src, alt) => (src ? `<a href="${src}">${alt || src}</a>` : alt));

// The prose of a body, as GitHub renders Markdown.
export function render(prose) {
  return imagesAsLinks(micromark(String(prose ?? ''), OPTIONS));
}

// One line (a subject, a trailer's value): its inline Markdown (code,
// emphasis, web links), never a block; an e-mail address stays text, since
// the host opens web links only.
export function inline(text) {
  // a line that would start a block (a heading, a quote, a list) is text
  const line = String(text ?? '').replace(/^([#>\-+*])/, '\\$1').replace(/^(\d+)([.)])/, '$1\\$2');
  const html = micromark(line, OPTIONS)
    .replace(/^<p>|<\/p>\n?$/g, '');
  return imagesAsLinks(html).replace(/<a href="mailto:[^"]*">([^<]*)<\/a>/g, '$1');
}

const ENTITIES = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: ' ' };
const text = (html) => html.replace(/<[^>]*>/g, ' ')
  .replace(/&(#x[\da-f]+|#\d+|\w+);/gi, (whole, name) => (name[0] === '#'
    ? String.fromCodePoint(name[1].toLowerCase() === 'x' ? parseInt(name.slice(2), 16) : Number(name.slice(1)))
    : ENTITIES[name] ?? whole))
  .replace(/\s+/g, ' ').trim();

// The start of a body, as plain text, for a row: its first block that is
// not code, rendered, its markup taken away.
export function preview(body) {
  const { prose } = parts(body);
  const first = prose.split(/\n\s*\n/).find((p) => p.trim() && !/^\s*(```|~~~|( {4}|\t))/.test(p)) ?? '';
  return text(render(first));
}
