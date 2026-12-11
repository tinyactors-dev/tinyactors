// The trace view's pure parts, in Node.js (mise run test): the span tree,
// the time format and the axis. Its rendering runs in a browser only.
import assert from 'node:assert/strict';

globalThis.HTMLElement = class {};
globalThis.customElements = { define() {}, get() {} };
const { buildTree, flatten, formatTime, ticks } = await import('../components/trace-view.mjs');
const { ago } = await import('../components/when.mjs');
const { inferLanguage, normalizeFiles, splitHighlightedLines } = await import('../components/source.mjs');
const { parseSourcePopoverTrigger } = await import('../components/source-popover.mjs');
const { normalizeFrame, formatHexPreview, summarizePayload } = await import('../components/protocol-log.mjs');

const span = (id, parent, start, end = start + 1) => ({ span: id, parent, start, end, name: id, attributes: {}, events: [], status: 0 });

// Children follow their parent, sorted by start; several roots stay at the
// top; a span whose parent is missing hangs under one row per parent.
const roots = buildTree([
  span('late-root', null, 50),
  span('child-b', 'root', 20),
  span('root', null, 0),
  span('child-a', 'root', 10),
  span('grandchild', 'child-a', 11),
  span('orphan-1', 'gone', 30),
  span('orphan-2', 'gone', 40),
]);
assert.deepEqual(roots.map((node) => node.key), ['root', 'missing:gone', 'late-root']);
assert.deepEqual(roots[0].children.map((node) => node.key), ['child-a', 'child-b']);
assert.equal(roots[0].size, 3);
assert.deepEqual(roots[1].children.map((node) => node.key), ['orphan-1', 'orphan-2']);
assert.equal(roots[1].start, 30);
assert.equal(roots[1].end, 41);

// Collapsing a row hides its descendants, not its siblings.
const rows = (collapsed) => flatten(roots, new Set(collapsed)).map(({ node, depth }) => `${depth}:${node.key}`);
assert.deepEqual(rows([]), ['0:root', '1:child-a', '2:grandchild', '1:child-b', '0:missing:gone', '1:orphan-1', '1:orphan-2', '0:late-root']);
assert.deepEqual(rows(['child-a', 'missing:gone']), ['0:root', '1:child-a', '1:child-b', '0:missing:gone', '0:late-root']);

// Time reads in the unit a person would say.
assert.deepEqual([0, 850, 12e3, 3.4e6, 30e9, 90e9, 900e9].map(formatTime), ['0', '850 ns', '12 µs', '3.40 ms', '30 s', '90 s', '15 min']);
assert.deepEqual(ticks(120e9).map(formatTime), ['0', '25 s', '50 s', '75 s', '100 s']);

// The newest post's date reads as a person says it: days under a week,
// then weeks, months and years; a date ahead of today reads as today.
const today = new Date(2026, 11, 4);
assert.deepEqual(
  ['2026-12-04', '2026-12-03', '2026-12-02', '2026-11-27', '2026-11-13', '2026-11-04', '2025-12-01', '2026-12-09'].map((date) => ago(date, today)),
  ['Today', 'Yesterday', '2d ago', '1w ago', '3w ago', '1mo ago', '1y ago', 'Today']);

// <ta-source> infers languages from extensions, normalizes file entries, and
// keeps multi-line syntax spans balanced across line splits.
assert.equal(inferLanguage('board.mjs'), 'javascript');
assert.equal(inferLanguage('checkout.ts'), 'typescript');
assert.equal(inferLanguage('reader.c'), 'c');
assert.equal(inferLanguage('order.scxml'), 'xml');
assert.equal(inferLanguage('README'), null);

const normalized = normalizeFiles([
  { name: 'app.js', src: '/examples/chess/app.js' },
  { file: 'reader.c', code: 'int x = 1;', startLine: 42 },
]);
assert.equal(normalized[0].language, 'javascript');
assert.equal(normalized[0].startLine, 1);
assert.equal(normalized[1].name, 'reader.c');
assert.equal(normalized[1].language, 'c');
assert.equal(normalized[1].startLine, 42);

assert.deepEqual(
  splitHighlightedLines('<span class="hljs-comment">/* line 1\n * line 2 */</span>\n<span class="hljs-keyword">const</span> x = 1;\n'),
  [
    '<span class="hljs-comment">/* line 1</span>',
    '<span class="hljs-comment"> * line 2 */</span>',
    '<span class="hljs-keyword">const</span> x = 1;',
  ],
);

// source-popover parses single-file, multi-file JSON, and template triggers
// while preserving GitHub href fallbacks and inferring filenames.
const singlePopover = parseSourcePopoverTrigger({
  src: '/examples/session-memory/workload.js',
  href: 'https://github.com/tinyactors-dev/tinyactors/blob/main/website/sites/tinyscript/examples/session-memory/workload.js',
  note: 'Session memory benchmark',
});
assert.equal(singlePopover.lines, true);
assert.equal(singlePopover.files.length, 1);
assert.equal(singlePopover.files[0].name, 'workload.js');
assert.equal(singlePopover.files[0].src, '/examples/session-memory/workload.js');
assert.equal(singlePopover.files[0].hrefLabel, 'GitHub ↗');
assert.equal(singlePopover.files[0].note, 'Session memory benchmark');

const multiPopover = parseSourcePopoverTrigger({
  filesJSON: JSON.stringify([
    { name: 'workload.js', src: '/examples/round-robin/workload.js' },
    { name: 'native.c', src: '/examples/round-robin/native.c', note: 'C11 host' },
  ]),
  href: 'https://github.com/tinyactors-dev/tinyactors',
  lines: false,
});
assert.equal(multiPopover.lines, false);
assert.equal(multiPopover.files.length, 2);
assert.equal(multiPopover.files[0].href, 'https://github.com/tinyactors-dev/tinyactors');
assert.equal(multiPopover.files[1].href, '');
assert.equal(multiPopover.files[1].note, 'C11 host');

const inlinePopover = parseSourcePopoverTrigger(
  { template: '#inline-script', file: 'snippet.ts' },
  (sel) => (sel === '#inline-script' ? { textContent: '\nexport const x: number = 1;\n' } : null),
);
assert.equal(inlinePopover.files[0].name, 'snippet.ts');
assert.equal(inlinePopover.files[0].code, 'export const x: number = 1;\n');

// <ta-protocol-log> normalizes host-protocol frames, previews CBOR wire hex,
// and elides long strings while keeping tuple arity faithful to version 1.
const rawCBOR = new Uint8Array([0x84, 0x00, 0x03, 0x64, 0x65, 0x63, 0x68, 0x6f]);
const reqFrame = normalizeFrame({
  tag: 0,
  id: 3,
  method: 'chess.render',
  payload: [{ turn: 'w', html: '<div>' + 'x'.repeat(200) + '</div>' }],
  cbor: rawCBOR,
  elapsedMS: 12.4,
  fuel: 42000,
}, 7);
assert.equal(reqFrame.seq, 7);
assert.equal(reqFrame.meta.icon, 'arrow-left');
assert.equal(reqFrame.meta.direction, 'guest-to-host');
assert.equal(reqFrame.bytes, 8);
assert.equal(reqFrame.hex, '84 00 03 64 65 63 68 6f');
assert.equal(reqFrame.tuple.length, 4);
assert.equal(reqFrame.tuple[0], 0);
assert.equal(reqFrame.tuple[1], 3);
assert.equal(reqFrame.tuple[2], 'chess.render');
assert.ok(reqFrame.tuple[3][0].html.includes('… ('), 'long HTML payload must be elided in detail view');

const replyFrame = normalizeFrame({
  tag: 2,
  id: 3,
  payload: { type: 'SELECT', sq: 52 },
  bytes: 26,
}, 8);
assert.equal(replyFrame.meta.icon, 'corner-down-right');
assert.equal(replyFrame.meta.direction, 'host-to-guest');
assert.equal(replyFrame.tuple.length, 3);
assert.equal(summarizePayload({ type: 'SELECT', sq: 52 }), '{ type: "SELECT", sq: 52 }');

const noteFrame = normalizeFrame({
  tag: 4,
  id: 99,
  method: 'console.write',
  payload: ['ok'],
  bytes: 19,
}, 9);
assert.equal(noteFrame.id, null, 'notifications carry no requestID');
assert.equal(noteFrame.tuple.length, 3);
assert.equal(formatHexPreview(new Uint8Array([0, 1, 2, 3, 4]), 3), '00 01 02 … (+2 B)');

console.log('the trace view builds, folds and labels its tree; a date reads as a person says it; <ta-source>, source-popover and <ta-protocol-log> normalize and format cleanly');
