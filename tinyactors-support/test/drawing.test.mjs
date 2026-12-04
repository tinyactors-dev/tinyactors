// A post's drawing (lib/news/drawing.mjs): the SVG vocabulary the site
// writes into a page, checked at the upload with the site's own lists.

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { DRAWING_ATTRIBUTES, DRAWING_ELEMENTS, drawingRefusal } from '../lib/news/drawing.mjs';
import { sniffImage } from '../lib/gateway.mjs';
import { imageRefusal } from '../lib/news/post.mjs';

const svg = (inner, attributes = '') => `<svg xmlns="http://www.w3.org/2000/svg"${attributes}>${inner}</svg>`;

test('a drawing of shapes, text, patterns and markers in the page\'s classes is one a post may hold', () => {
  const drawing = `<?xml version="1.0" encoding="UTF-8"?>\n<!-- an order -->\n${svg(
    '<title>An order</title><defs><marker id="a" orient="auto"><path d="M0 0L10 5L0 10z" class="figure__accent-head"/></marker>'
    + '<pattern id="p" width="8" height="8" patternUnits="userSpaceOnUse"><path d="M8 0H0V8" class="figure__grid-minor"/></pattern></defs>'
    + '<rect width="10" height="10" fill="url(#p)"/><path d="M0 0H9" class="figure__accent-trace" marker-end="url(#a)"/>'
    + '<text x="1" y="2" class="figure__mono figure__ink" font-size="12">placed &amp; paid &#8594;</text>',
    ' class="figure__sheet" viewBox="0 0 10 10"')}\n`;
  assert.equal(drawingRefusal(drawing), null);
  assert.equal(sniffImage(Buffer.from(drawing)), 'image/svg+xml');
  assert.equal(sniffImage(Buffer.from(svg(''))), 'image/svg+xml');
});

test('everything else is refused, naming what', () => {
  const cases = [
    [svg('<script>fetch("/")</script>'), /^the element <script> is not one/],
    [svg('<foreignObject/>'), /^the element <foreignObject>/],
    [svg('<a href="https://example.com"><rect/></a>'), /^the element <a>/],
    [svg('<image href="x.png"/>'), /^the element <image>/],
    [svg('<style>rect{}</style>'), /^the element <style>/],
    [svg('<use href="#a"/>'), /^the element <use>/],
    [svg('<rect onclick="x()"/>'), /^the attribute onclick on <rect>/],
    [svg('<rect style="fill:red"/>'), /^the attribute style on <rect>/],
    [svg('<rect xlink:href="#a"/>'), /^the attribute xlink:href on <rect>/],
    [svg('<rect fill="red"/>'), /^fill="red" on <rect>: a drawing's colors are its figure__\* classes/],
    [svg('<rect stroke="url(https://example.com/#a)"/>'), /^stroke=/],
    [svg('<path marker-end="url(data:x)"/>'), /^marker-end=/],
    [svg('<rect class="figure__chip evil"/>'), /^the class "evil" on <rect>/],
    ['<!DOCTYPE svg [<!ENTITY a "b">]>' + svg(''), /DOCTYPE/],
    [svg('<text>&a;</text>'), /^an entity other than/],
    [svg('<text><![CDATA[x]]></text>'), /CDATA/],
    [svg('<?php echo 1 ?>'), /^a processing instruction/],
    ['<svg><rect/></svg>', /^the <svg> element is not in the SVG namespace/],
    ['<g xmlns="http://www.w3.org/2000/svg"/>', /^the drawing's root is <g>/],
    [svg('<g><rect/>'), /^<\/svg> closes no open element/],
    [svg('') + svg(''), /^a second element after <svg>/],
    [svg('<rect x="1" x="2"/>'), /^<rect> has x twice/],
    ['', /^no <svg> element/],
  ];
  for (const [text, reason] of cases) assert.match(String(drawingRefusal(text)), reason, text);
});

test('the lists are the site\'s: what render/site.xsl writes into a post\'s page', () => {
  const xsl = new URL('../../website/render/site.xsl', import.meta.url);
  let source;
  try { source = readFileSync(xsl, 'utf8'); } catch { return; } // a checkout without the website
  const list = (name) => JSON.parse(`[${source.match(new RegExp(`name="f:${name}" select="\\(([^)]*)\\)"`))[1].replaceAll("'", '"')}]`);
  assert.deepEqual(list('svg-elements'), DRAWING_ELEMENTS);
  assert.deepEqual(list('svg-attributes'), DRAWING_ATTRIBUTES);
});

test('an .svg upload is a drawing: image/svg+xml, at most 512 KB', () => {
  const file = { name: 'flow.svg', type: 'image/svg+xml', size: 1000, sha256: 'a'.repeat(64) };
  assert.equal(imageRefusal(file), null);
  assert.match(imageRefusal({ ...file, size: 600 * 1024 }), /a drawing is at most 524288 bytes/);
  assert.match(imageRefusal({ ...file, type: 'image/png' }), /flow.svg is image\/png: name it .png/);
});
