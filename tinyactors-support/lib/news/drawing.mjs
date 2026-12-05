// A post's drawing: an SVG file the site writes into the post's page
// (website/kit/render/site.xsl, mode post-svg), so it may hold only the drawing
// vocabulary: shapes, text, patterns and markers, coloured by the page's
// figure__* classes, and moved by SVG's own animation of opacity, stroke
// and position (animate, animateMotion; never of a link or a class). One
// <style> right under <svg> colours the drawing where the page's classes
// are missing (Obsidian, a file viewer); the page drops it. The site's
// build stops on anything else; this check refuses it at the upload, with
// the same lists, so the writer hears it before the build. A strict
// reading of XML: no DOCTYPE, no CDATA, no processing instruction past the
// declaration, no entity but XML's five and character references. Pure: the newsroom's charts run it too.

export const SVG = 'http://www.w3.org/2000/svg';
export const DRAWING_ELEMENTS = ['svg', 'g', 'defs', 'title', 'desc', 'pattern', 'marker', 'clipPath', 'path', 'rect', 'circle', 'ellipse',
  'line', 'polyline', 'polygon', 'text', 'tspan', 'animate', 'animateMotion'];
export const DRAWING_ATTRIBUTES = ['id', 'class', 'viewBox', 'preserveAspectRatio', 'x', 'y', 'x1', 'y1', 'x2', 'y2', 'cx', 'cy', 'r', 'rx', 'ry',
  'width', 'height', 'd', 'points', 'transform', 'dx', 'dy', 'patternUnits', 'patternContentUnits', 'patternTransform', 'clipPathUnits',
  'markerWidth', 'markerHeight', 'markerUnits', 'refX', 'refY', 'orient', 'marker-start', 'marker-mid', 'marker-end', 'clip-path', 'fill',
  'stroke', 'text-anchor', 'dominant-baseline', 'font-size', 'font-weight', 'font-style', 'letter-spacing', 'stroke-width',
  'stroke-dasharray', 'stroke-linecap', 'stroke-linejoin', 'opacity', 'fill-opacity', 'stroke-opacity',
  'attributeName', 'values', 'keyTimes', 'keyPoints', 'keySplines', 'calcMode', 'dur', 'repeatCount', 'path', 'rotate'];
// What an animation may change, and the shape of its other attributes' values.
export const ANIMATED = ['opacity', 'fill-opacity', 'stroke-opacity', 'stroke-dashoffset', 'stroke-dasharray'];
const ANIMATION = ['animate', 'animateMotion'];
const VALUE = {
  attributeName: (v) => ANIMATED.includes(v),
  values: (v) => /^[0-9.;\s-]*$/.test(v),
  keyTimes: (v) => /^[0-9.;\s]*$/.test(v),
  keyPoints: (v) => /^[0-9.;\s]*$/.test(v),
  keySplines: (v) => /^[0-9.;,\s]*$/.test(v),
  calcMode: (v) => ['discrete', 'linear', 'paced', 'spline'].includes(v),
  dur: (v) => /^[0-9]+(\.[0-9]+)?(ms|s)$/.test(v),
  repeatCount: (v) => /^(indefinite|[0-9]+(\.[0-9]+)?)$/.test(v),
  path: (v) => /^[MmLlHhVvCcSsQqTtAaZz0-9.,\s-]*$/.test(v),
  rotate: (v) => /^(auto|auto-reverse|-?[0-9]+(\.[0-9]+)?)$/.test(v),
};
// Why a preview style is not one a drawing may hold, or null: plain rules, nothing fetched.
export function styleRefusal(css) {
  if (/@import|@font-face|\\|<|expression\(/i.test(css)) return 'its <style> imports, escapes or loads something: plain rules only';
  if (/url\(\s*(?!['"]?#)/i.test(css)) return 'its <style> names a url( ) outside the drawing';
  return null;
}
const REFERENCE = /^(none|url\(#[A-Za-z0-9_-]+\))$/;
const NAME = /^[A-Za-z_][A-Za-z0-9_.:-]*/;
const ATTRIBUTE = /^\s+([A-Za-z_][A-Za-z0-9_.:-]*)\s*=\s*("([^"<]*)"|'([^'<]*)')/;
const ENTITY = /&(?!(lt|gt|amp|quot|apos|#[0-9]+|#x[0-9A-Fa-f]+);)/;

// Why the text is not a drawing a post may hold, or null.
export function drawingRefusal(text) {
  let at = 0;
  const source = String(text).replace(/^﻿/, '');
  const skip = () => { while (at < source.length && /\s/.test(source[at])) at += 1; };
  skip();
  if (source.startsWith('<?xml', at)) {
    const end = source.indexOf('?>', at);
    if (end < 0) return 'the XML declaration is not closed';
    at = end + 2;
  }
  const open = [];
  let root = false;
  while (at < source.length) {
    const lt = source.indexOf('<', at);
    const between = source.slice(at, lt < 0 ? source.length : lt);
    if (ENTITY.test(between)) return 'an entity other than &lt; &gt; &amp; &quot; &apos; or a character reference';
    if (!open.length && between.trim() !== '') return 'text outside the <svg> element';
    if (lt < 0) break;
    at = lt;
    if (source.startsWith('<!--', at)) {
      const end = source.indexOf('-->', at + 4);
      if (end < 0) return 'a comment is not closed';
      at = end + 3;
      continue;
    }
    if (source.startsWith('<!', at)) return 'a DOCTYPE or CDATA section: a drawing is plain SVG';
    if (source.startsWith('<?', at)) return 'a processing instruction: a drawing is plain SVG';
    if (source.startsWith('</', at)) {
      const name = NAME.exec(source.slice(at + 2));
      if (!name || name[0] !== open[open.length - 1]) return `</${name ? name[0] : ''}> closes no open element`;
      at += 2 + name[0].length;
      skip();
      if (source[at] !== '>') return `</${name[0]}> is not closed`;
      at += 1;
      open.pop();
      continue;
    }
    const name = NAME.exec(source.slice(at + 1));
    if (!name) return 'a "<" that opens no element';
    if (root && !open.length) return 'a second element after <svg>';
    const element = name[0];
    if (element === 'style') {
      if (open.length !== 1) return 'a <style> is right under <svg>, once';
      const close = source.indexOf('</style>', at);
      const head = /^<style\s*>/.exec(source.slice(at));
      if (!head || close < 0) return 'a <style> has no attributes, and is closed by </style>';
      const refusal = styleRefusal(source.slice(at + head[0].length, close));
      if (refusal) return refusal;
      at = close + '</style>'.length;
      continue;
    }
    if (!DRAWING_ELEMENTS.includes(element)) return `the element <${element}> is not one a post's drawing may hold (${DRAWING_ELEMENTS.join(', ')})`;
    if (!open.length && element !== 'svg') return `the drawing's root is <${element}>, not <svg>`;
    at += 1 + element.length;
    const seen = new Set();
    let namespace = null;
    for (;;) {
      const attribute = ATTRIBUTE.exec(source.slice(at));
      if (!attribute) break;
      at += attribute[0].length;
      const [, key, , double, single] = attribute;
      const value = double ?? single;
      if (seen.has(key)) return `<${element}> has ${key} twice`;
      seen.add(key);
      if (ENTITY.test(value)) return `${key} on <${element}>: an entity other than XML's own`;
      if (key === 'xmlns') { namespace = value; continue; }
      if (!DRAWING_ATTRIBUTES.includes(key)) return `the attribute ${key} on <${element}> is not one a post's drawing may hold`;
      if (key === 'class') {
        const bad = value.trim().split(/\s+/).find((c) => c && !/^figure__[a-z0-9-]+$/.test(c));
        if (bad) return `the class "${bad}" on <${element}>: a drawing's classes are figure__* (its colors come from the page)`;
      }
      if (VALUE[key] && !VALUE[key](value)) return `${key}="${value}" on <${element}> is not one a drawing's animation may say${key === 'attributeName' ? ` (it may change ${ANIMATED.join(', ')})` : ''}`;
      if (key === 'fill' && ANIMATION.includes(element)) {
        if (!/^(freeze|remove)$/.test(value)) return `fill="${value}" on <${element}>: freeze or remove`;
        continue;
      }
      if ((key === 'fill' || key === 'stroke') && !REFERENCE.test(value))
        return `${key}="${value}" on <${element}>: a drawing's colors are its figure__* classes; fill and stroke may say only none or url(#id)`;
      if (/^(marker-(start|mid|end)|clip-path)$/.test(key) && !REFERENCE.test(value)) return `${key}="${value}" on <${element}> names no element of the drawing`;
    }
    if (!open.length && namespace !== SVG) return `the <svg> element is not in the SVG namespace (xmlns="${SVG}")`;
    if (open.length && namespace !== null && namespace !== SVG) return `<${element}> is in another namespace`;
    skip();
    if (source.startsWith('/>', at)) { at += 2; if (!open.length) root = true; continue; }
    if (source[at] !== '>') return `<${element}> is not closed, or has an attribute that is not name="value"`;
    at += 1;
    open.push(element);
    root = true;
  }
  if (open.length) return `<${open[open.length - 1]}> is not closed`;
  if (!root) return 'no <svg> element';
  return null;
}
