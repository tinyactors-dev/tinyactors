// A news post's Markdown as the website's XML: one total, deterministic
// conversion over the subset the schema can say, exactly as
// website/docs/news-markdown.md describes the post (its example converts
// to website/kit/test/news/hibernating-carts.xml byte for byte, a test).
// It never throws: every problem comes back at once, each with its line,
// and the XML only when there are none. Pure: no I/O, no clock, no
// imports but its siblings, so the post chart runs it on QuickJS (it is a
// module of the image) and the server imports the same file.
//
//   ---
//   title: Snapshots you can read
//   description: A snapshot is now a file you can open without a host.
//   slug: readable-snapshots          (else from the file name)
//   share_image: inspector.png        (one of the post's images)
//   mood_image: forest.jpg            (an image of the post, drawn behind the page)
//   draft: false
//   ---
//   The first paragraph is the lede.
//
//   ## A heading is a section
//
//   A paragraph is a passage, of any length (a post is of kind news,
//   which people write: the site's limits on words and sentences are not
//   its), with `code`, *emphasis*, **strong** and [links](https://example.com).
//
//   ![What it shows, for a reader who cannot see it](inspector.png "A caption")
//
//   ![What it shows, shown under it](flow.svg)    (a drawing: written into
//                                                 the page, in the site's colors)
//
//   ```javascript
//   code, with its language
//   ```
//
//   - a list
//   - of items

export const FRONT_MATTER = ['title', 'description', 'slug', 'share_image', 'mood_image', 'draft'];
// Keys an older note may still have, which mean nothing now: skipped without a word.
const IGNORED = ['kind'];
// Every post is of the site's page kind news, and only a post is.
export const KIND = 'news';
export const SLUG = /^[a-z0-9]+(-[a-z0-9]+)*$/;
// A post's images: pictures (png, jpg, webp) and drawings (svg, which the
// page holds in itself: lib/news/drawing.mjs). A share or mood image is a picture.
export const IMAGE_NAME = /^[a-z0-9]+(-[a-z0-9]+)*\.(png|jpg|webp|svg)$/;
export const PICTURE_NAME = /^[a-z0-9]+(-[a-z0-9]+)*\.(png|jpg|webp)$/;
export const DRAWING_NAME = /\.svg$/;
export const NAMESPACE = 'https://www.tinyactors.dev/ns/site';
export const SITE_ORIGIN = 'https://tinyactors.dev';
// A post's audiences (site.xml's ids), always these.
export const AUDIENCES = 'tech-lead agent-platform workflow-tester';

// A fence's language as the schema names it.
const LANGUAGES = {
  xml: 'xml', scxml: 'scxml', javascript: 'javascript', js: 'javascript', mjs: 'javascript', typescript: 'typescript',
  ts: 'typescript', python: 'python', py: 'python', c: 'c', shell: 'shell', sh: 'shell', bash: 'shell', console: 'shell',
  zsh: 'shell', yaml: 'yaml', yml: 'yaml', toml: 'toml', json: 'json', jsonl: 'jsonl', markdown: 'markdown', md: 'markdown',
  text: 'text', txt: 'text', plain: 'text', '': 'text',
};

// An image's name as the site keeps it: a JPEG named .jpeg is saved as .jpg.
export function imageName(name) { return String(name).replace(/\.jpeg$/, '.jpg'); }

export function escapeXML(text) {
  return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
}

// A heading's id: its text without markup, lowercased, each run of other
// characters than a-z and 0-9 one "-", none at either end, "s-" before a
// digit; '' when nothing is left (refused).
export function headingID(text) {
  const id = plain(text).toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '');
  return /^[0-9]/.test(id) ? `s-${id}` : id;
}

// Inline Markdown as the text the schema counts: markup gone, a link's text kept.
export function plain(text) {
  return String(text).replace(/\\(.)/g, '$1').replace(/!?\[((?:[^\]\\]|\\.)*)\]\([^()]*\)/g, '$1')
    .replace(/`+/g, '').replace(/\*\*|__/g, '').replace(/(^|[^\w])[*_]|[*_](?=[^\w]|$)/g, '$1');
}


// --- front matter ----------------------------------------------------------------

// {fields, body, bodyLine, problems}: the front matter's flat `key: value`
// lines (a value bare, or in double or single quotes), and where the body starts.
export function frontMatter(text) {
  const lines = String(text).replace(/\r\n?/g, '\n').split('\n');
  const problems = [], fields = {};
  if (lines[0] !== '---') {
    problems.push({ line: 1, message: 'a post starts with front matter: a line "---", then title and description, then "---"' });
    return { fields, lines, start: 0, problems };
  }
  let end = -1;
  for (let i = 1; i < lines.length; i++) if (lines[i] === '---') { end = i; break; }
  if (end < 0) {
    problems.push({ line: 1, message: 'the front matter has no closing "---" line' });
    return { fields, lines, start: lines.length, problems };
  }
  for (let i = 1; i < end; i++) {
    const line = lines[i];
    if (line.trim() === '' || /^\s*#/.test(line)) continue;
    const m = /^([A-Za-z_][A-Za-z0-9_-]*):\s*(.*)$/.exec(line);
    if (!m) { problems.push({ line: i + 1, message: `not a "key: value" line: ${line.trim()}` }); continue; }
    const key = m[1];
    let value = m[2].trim();
    if (IGNORED.indexOf(key) >= 0) continue;
    if (FRONT_MATTER.indexOf(key) < 0) {
      problems.push({ line: i + 1, message: `unknown front matter key ${key} (known: ${FRONT_MATTER.join(', ')})` });
      continue;
    }
    if (Object.prototype.hasOwnProperty.call(fields, key)) { problems.push({ line: i + 1, message: `${key} is given twice` }); continue; }
    const quoted = /^"((?:[^"\\]|\\.)*)"$/.exec(value) || /^'((?:[^']|'')*)'$/.exec(value);
    if (quoted) value = value[0] === '"' ? quoted[1].replace(/\\(.)/g, '$1') : quoted[1].replace(/''/g, "'");
    else if (/^["']/.test(value)) { problems.push({ line: i + 1, message: `${key}: an unclosed quote` }); continue; }
    fields[key] = { value, line: i + 1 };
  }
  return { fields, lines, start: end + 1, problems };
}

// The front matter's meaning: {title, description, slug, kind (always news), shareImage,
// moodImage, draft} and the problems with it. `fileSlug`: the slug from the note's name.
export function meta(fields, fileSlug, problems) {
  const get = (key) => (fields[key] ? fields[key].value : undefined);
  const line = (key) => (fields[key] ? fields[key].line : 1);
  const out = { title: get('title') || '', description: get('description') || '', slug: get('slug') || fileSlug || '',
                kind: KIND, shareImage: get('share_image') || null, moodImage: get('mood_image') || null, draft: false };
  if (!out.title) problems.push({ line: 1, message: 'the front matter needs a title' });
  else {
    inline(out.title, line('title'), problems, { em: true, code: true }, 'the title (the headline)');
    if (/\.\s*$/.test(out.title)) problems.push({ line: line('title'), message: 'the title ends with a period: a headline does not' });
  }
  if (!out.description) problems.push({ line: 1, message: 'the front matter needs a description: one or two sentences for search results and link previews' });
  else {
    if (!/[.!?]\s*$/.test(out.description)) problems.push({ line: line('description'), message: 'the description ends as a sentence does, with ".", "!" or "?"' });
    if (/[`*_[\]<]/.test(out.description)) problems.push({ line: line('description'), message: 'the description is plain text: no Markdown' });
    if (out.description.length > 200) problems.push({ line: line('description'), message: `the description has ${out.description.length} characters: at most 200` });
  }
  if (!SLUG.test(out.slug)) {
    problems.push({ line: line('slug'), message: out.slug ? `the slug ${out.slug} is not lowercase words joined by "-"` : 'no slug: give one, or name the note by it' });
  } else if (out.slug.length > 64) problems.push({ line: line('slug'), message: 'the slug is longer than 64 characters' });
  const draft = get('draft');
  if (draft !== undefined) {
    if (draft === 'true' || draft === 'false') out.draft = draft === 'true';
    else problems.push({ line: line('draft'), message: `draft is ${draft}: true or false` });
  }
  if (out.shareImage !== null) out.shareImage = imageName(out.shareImage);
  if (out.shareImage !== null && !PICTURE_NAME.test(out.shareImage))
    problems.push({ line: line('share_image'), message: `share_image ${out.shareImage} is not a picture's name (lowercase words joined by "-", .png, .jpg or .webp: a share card is a picture)` });
  if (out.moodImage !== null) out.moodImage = imageName(out.moodImage);
  if (out.moodImage !== null && !PICTURE_NAME.test(out.moodImage))
    problems.push({ line: line('mood_image'), message: `mood_image ${out.moodImage} is not a picture's name (lowercase words joined by "-", .png, .jpg or .webp)` });
  return out;
}

// --- inline text -------------------------------------------------------------------

// Running text as the schema's inline content: `code`, *em* or _em_,
// **strong**, [text](https://...). `allow`: which elements may appear
// (a heading takes em and code only; a link's text, em and code).
// Problems go to `problems` with `line`.
// `where` names the place in a refusal; `pages` is the site's origin and
// its paths' page ids ({origin, paths}), so a link to the site names the
// page (`to`).
export function inline(text, line, problems, allow = { em: true, strong: true, code: true, link: true }, where, pages) {
  const here = where ? ` in ${where}` : '';
  let out = '', i = 0;
  const s = String(text);
  const literal = (c) => { out += escapeXML(c); };
  while (i < s.length) {
    const c = s[i];
    if (c === '\\' && i + 1 < s.length && /[\\`*_[\]()!#<>-]/.test(s[i + 1])) { literal(s[i + 1]); i += 2; continue; }
    if (c === '`') {
      let ticks = 1;
      while (s[i + ticks] === '`') ticks++;
      const fence = '`'.repeat(ticks), close = s.indexOf(fence, i + ticks);
      if (close < 0) { literal(fence); i += ticks; continue; }
      let code = s.slice(i + ticks, close);
      if (/^ .* $/.test(code)) code = code.slice(1, -1);
      if (!allow.code) problems.push({ line, message: `code is not allowed${here || ' here'}` });
      else if (code.trim() === '') problems.push({ line, message: 'empty code' });
      else out += `<code>${escapeXML(code)}</code>`;
      i = close + ticks;
      continue;
    }
    if (c === '!' && s[i + 1] === '[') {
      problems.push({ line, message: 'an image stands alone in its paragraph: ![alt](name.png) on a line of its own' });
      const image = /^!\[(?:[^\]\\]|\\.)*\]\([^()]*\)/.exec(s.slice(i));
      i += image ? image[0].length : 1;
      continue;
    }
    if (c === '[' && s[i + 1] === '^') {
      const end = s.indexOf(']', i);
      problems.push({ line, message: 'a footnote: say it in the sentence, or link its source' });
      i = end < 0 ? s.length : end + 1;
      continue;
    }
    if (c === '[') {
      const m = /^\[((?:[^\]\\]|\\.)*)\]\(([^()\s]*)\)/.exec(s.slice(i));
      if (m) {
        const href = m[2];
        if (!allow.link) problems.push({ line, message: `a link is not allowed${here || ' here'}` });
        else if (!/^https:\/\/\S+$/.test(href)) problems.push({ line, message: `the link ${href || '(empty)'} is not an https URL` });
        else if (m[1].trim() === '') problems.push({ line, message: `the link to ${href} has no text` });
        else {
          const label = inline(m[1], line, problems, { em: true, code: true });
          const page = sitePage(href, pages);
          out += page ? `<link to="${escapeXML(page.to)}"${page.section ? ` section="${escapeXML(page.section)}"` : ''}>${label}</link>`
                      : `<link href="${escapeXML(href)}">${label}</link>`;
        }
        i += m[0].length;
        continue;
      }
      const ref = /^\[((?:[^\]\\]|\\.)*)\]\[[^\]]*\]/.exec(s.slice(i));
      if (ref) {
        problems.push({ line, message: 'a reference-style link: write [text](https://...) in place' });
        i += ref[0].length;
        continue;
      }
    }
    if ((c === '*' && s[i + 1] === '*') || (c === '_' && s[i + 1] === '_')) {
      const mark = c + c, close = s.indexOf(mark, i + 2);
      if (close > i + 2 && s[i + 2] !== ' ') {
        if (!allow.strong) problems.push({ line, message: `strong text is not allowed${here || ' here'}` });
        else out += `<strong>${inline(s.slice(i + 2, close), line, problems, { em: true, code: true })}</strong>`;
        i = close + 2;
        continue;
      }
    }
    if ((c === '*' || c === '_') && s[i + 1] !== ' ' && s[i + 1] !== undefined && !(c === '_' && /\w/.test(s[i - 1] || ''))) {
      let close = -1;
      for (let j = i + 1; j < s.length; j++) {
        if (s[j] === c && s[j + 1] !== c && s[j - 1] !== ' ' && !(c === '_' && /\w/.test(s[j + 1] || ''))) { close = j; break; }
      }
      if (close > i + 1) {
        if (!allow.em) problems.push({ line, message: `emphasis is not allowed${here || ' here'}` });
        else out += `<em>${inline(s.slice(i + 1, close), line, problems, {})}</em>`;
        i = close + 1;
        continue;
      }
    }
    if (c === '<' && /^<\/?[A-Za-z]/.test(s.slice(i))) {
      problems.push({ line, message: 'HTML is not part of a post: write Markdown' });
      const end = s.indexOf('>', i);
      i = end < 0 ? s.length : end + 1;
      continue;
    }
    literal(c);
    i++;
  }
  return out;
}

// A link to a page of the site, as {to, section}, or null.
function sitePage(href, pages) {
  if (!pages || href.indexOf(pages.origin + '/') !== 0) return null;
  const rest = href.slice(pages.origin.length), hash = rest.indexOf('#');
  const path = hash < 0 ? rest : rest.slice(0, hash), section = hash < 0 ? '' : rest.slice(hash + 1);
  const id = Object.prototype.hasOwnProperty.call(pages.paths, path) ? pages.paths[path] : null;
  return id ? { to: id, section } : null;
}

// --- blocks ---------------------------------------------------------------------------

// The body's blocks, each with its line: {type: heading|paragraph|code|image|list|refused, ...}
function blocks(lines, start, problems) {
  const out = [];
  let i = start;
  while (i < lines.length) {
    const line = lines[i], n = i + 1;
    if (line.trim() === '') { i++; continue; }
    const fence = /^(\s*)(```+|~~~+)\s*([A-Za-z0-9_+-]*)\s*$/.exec(line);
    if (fence) {
      const close = fence[2], body = [];
      let j = i + 1;
      while (j < lines.length && !(lines[j].trim().startsWith(close) && lines[j].trim().replace(/[`~]/g, '') === '')) body.push(lines[j++]);
      if (j >= lines.length) problems.push({ line: n, message: 'a code block that is never closed' });
      out.push({ type: 'code', line: n, language: fence[3], text: body.join('\n') });
      i = j + 1;
      continue;
    }
    const heading = /^(#{1,6})\s+(.*?)\s*#*\s*$/.exec(line);
    if (heading) {
      out.push({ type: 'heading', line: n, level: heading[1].length, text: heading[2] });
      i++;
      continue;
    }
    if (/^ {0,3}([-*_])(\s*\1){2,}\s*$/.test(line)) { out.push({ type: 'refused', line: n, what: 'a horizontal rule: a new section is a ## heading' }); i++; continue; }
    if (/^\s*>/.test(line)) {
      out.push({ type: 'refused', line: n, what: 'a quotation block: quote in a passage, with its source as a link' });
      while (i < lines.length && /^\s*>/.test(lines[i])) i++;
      continue;
    }
    if (/^\s*\|/.test(line)) {
      out.push({ type: 'refused', line: n, what: 'a table: a post has no tables yet; use a list' });
      while (i < lines.length && /^\s*\|/.test(lines[i])) i++;
      continue;
    }
    const item = /^( {0,3})([-*+]|\d+[.)])\s+(.*)$/;
    if (item.test(line)) {
      const ordered = /\d/.test(item.exec(line)[2]), items = [];
      while (i < lines.length && lines[i].trim() !== '') {
        const m = item.exec(lines[i]);
        if (m && m[1].length > 1 && items.length) {
          problems.push({ line: i + 1, message: 'a list inside a list: a post\'s lists are flat' });
          items[items.length - 1].text += ` ${m[3]}`;
        } else if (m) {
          if (/\d/.test(m[2]) !== ordered) problems.push({ line: i + 1, message: 'a list mixes numbered and bulleted items' });
          items.push({ line: i + 1, text: m[3] });
        } else if (/^\s+\S/.test(lines[i]) && items.length) {
          if (/^\s*([-*+]|\d+[.)])\s+/.test(lines[i])) problems.push({ line: i + 1, message: 'a list inside a list: a post\'s lists are flat' });
          items[items.length - 1].text += ` ${lines[i].trim()}`;
        } else break;
        i++;
      }
      out.push({ type: 'list', line: n, ordered, items });
      continue;
    }
    if (/^ {0,3}\[[^\]]+\]:\s*\S/.test(line)) {
      out.push({ type: 'refused', line: n, what: /^ {0,3}\[\^/.test(line) ? 'a footnote: say it in the sentence, or link its source' : 'a link definition: write [text](https://...) in place' });
      i++;
      continue;
    }
    const para = [];
    while (i < lines.length && lines[i].trim() !== '' && !/^(\s*)(```|~~~)/.test(lines[i]) && !/^#{1,6}\s/.test(lines[i])
           && !(para.length && item.test(lines[i]))) {
      if (i + 1 < lines.length && lines[i + 1].trim() !== '' && (/ {2,}$/.test(lines[i]) || /\\$/.test(lines[i])))
        problems.push({ line: i + 1, message: 'a hard line break: a paragraph is one run of text; start a new paragraph instead' });
      para.push(lines[i++].trim().replace(/\\$/, ''));
    }
    const text = para.join(' ');
    const image = /^!\[((?:[^\]\\]|\\.)*)\]\(\s*([^\s()]+)(?:\s+"((?:[^"\\]|\\.)*)")?\s*\)$/.exec(text);
    if (image) out.push({ type: 'image', line: n, alt: image[1], name: image[2], caption: image[3] });
    else if (/^<[A-Za-z!/]/.test(text)) out.push({ type: 'refused', line: n, what: 'HTML: write Markdown' });
    else out.push({ type: 'paragraph', line: n, text });
  }
  return out;
}

// --- the conversion ---------------------------------------------------------------------

// options: {slug: the note's name as a slug, date: 'YYYY-MM-DD' (the day it
// was first published), author: {name, src, href}, images: {name: anything}
// (what was uploaded), sections: the ids of the published revision's
// sections, kept by position, pages: {path: page id} of the site (a link
// to one of them names the page), origin: the site's (tinyactors.dev's
// by default), audiences: the ids of its audiences the post is for (the
// site's site.xml; tinyactors.dev's by default)}.
// Answers {meta, problems, xml (null with problems), images (the names it
// shows, in order, then its mood image: what the site gets), sections (their ids)}.
export function convert(text, options) {
  const opts = options || {};
  const problems = [];
  const fm = frontMatter(text);
  for (const p of fm.problems) problems.push(p);
  const m = meta(fm.fields, opts.slug, problems);
  const uploaded = opts.images || {};
  const kept = opts.sections || [];
  const pages = opts.pages ? { origin: opts.origin || SITE_ORIGIN, paths: opts.pages } : null;
  const shown = [], ids = [];
  let lede = null;
  const sections = [];
  let current = null;
  const text_ = (t, line) => inline(t, line, problems, undefined, undefined, pages);
  for (const b of blocks(fm.lines, fm.start, problems)) {
    if (b.type === 'refused') { problems.push({ line: b.line, message: `not part of a post: ${b.what}` }); continue; }
    if (b.type === 'heading') {
      if (b.level === 1) { problems.push({ line: b.line, message: 'a # heading: the title is the front matter\'s; a section is ##' }); continue; }
      if (b.level > 2) { problems.push({ line: b.line, message: `a ${'#'.repeat(b.level)} heading: a post's sections are ## headings, with no sections inside them` }); continue; }
      const title = b.text;
      let id = sections.length < kept.length ? kept[sections.length] : headingID(title);
      if (id === '') problems.push({ line: b.line, message: 'a heading with no letters or digits gives its section no id' });
      else if (ids.indexOf(id) >= 0) {
        let k = 2;
        while (ids.indexOf(`${id}-${k}`) >= 0) k++;
        id = `${id}-${k}`;
      }
      ids.push(id);
      if (plain(title).trim() === '') problems.push({ line: b.line, message: 'a heading has words' });
      if (/\.\s*$/.test(title)) problems.push({ line: b.line, message: 'a heading does not end with a period' });
      current = { id, line: b.line, heading: inline(title, b.line, problems, { em: true, code: true }, 'a heading'), blocks: [] };
      sections.push(current);
      continue;
    }
    if (!current) {
      if (b.type === 'paragraph' && lede === null) { lede = text_(b.text, b.line); continue; }
      problems.push({ line: b.line, message: lede === null
        ? 'a post opens with a paragraph, its lede, before the first ## heading'
        : 'only one paragraph, the lede, comes before the first ## heading' });
      continue;
    }
    switch (b.type) {
      case 'paragraph': {
        current.blocks.push(`<passage>${text_(b.text, b.line)}</passage>`);
        break;
      }
      case 'code': {
        const language = LANGUAGES[String(b.language).toLowerCase()];
        if (!language) problems.push({ line: b.line, message: `the language ${b.language} is not one the site shows (${Object.keys(LANGUAGES).filter((k) => k).join(', ')})` });
        if (b.text.trim() === '') problems.push({ line: b.line, message: 'an empty code block' });
        current.blocks.push(`<code language="${language || 'text'}"><![CDATA[\n${b.text.split(']]>').join(']]]]><![CDATA[>')}\n]]></code>`);
        break;
      }
      case 'image': {
        const name = imageName(b.name);
        if (!IMAGE_NAME.test(name)) {
          problems.push({ line: b.line, message: `${b.name} is not an image of the post: name it in lowercase words joined by "-", .png, .jpg, .webp or .svg` });
          break;
        }
        if (!Object.prototype.hasOwnProperty.call(uploaded, name)) problems.push({ line: b.line, message: `the image ${name} is not uploaded` });
        const alt = b.alt.replace(/\\(.)/g, '$1').replace(/\s+/g, ' ').trim();
        if (alt === '') problems.push({ line: b.line, message: `the image ${name} needs its alt text: ![what it shows](${name})` });
        if (shown.indexOf(name) < 0) shown.push(name);
        if (DRAWING_NAME.test(name)) {
          // a drawing's alt text is its caption, shown under it
          if (b.caption) problems.push({ line: b.line, message: `the drawing ${name} shows its alt text under it: give it no caption` });
          current.blocks.push(`<figure src="../images/news/${m.slug}/${name}">\n      <description>${text_(b.alt, b.line)}</description>\n    </figure>`);
          break;
        }
        const open = `<image src="../images/news/${m.slug}/${name}" alt="${escapeXML(alt)}"`;
        current.blocks.push(b.caption ? `${open}>\n      <caption>${text_(b.caption, b.line)}</caption>\n    </image>` : `${open}/>`);
        break;
      }
      case 'list': {
        const items = b.items.map((it) => `      <item><text>${text_(it.text, it.line)}</text></item>`);
        current.blocks.push(`<list${b.ordered ? ' ordered="true"' : ''}>\n${items.join('\n')}\n    </list>`);
        break;
      }
    }
  }
  if (lede === null && problems.every((p) => p.message.indexOf('lede') < 0))
    problems.push({ line: fm.start + 1, message: 'a post opens with a paragraph, its lede, before the first ## heading' });
  if (lede !== null && !sections.length) problems.push({ line: fm.start + 1, message: 'a post has at least one ## section after its lede' });
  sections.forEach((x) => { if (!x.blocks.length) problems.push({ line: x.line, message: 'a section with nothing under its heading' }); });
  // A share image the post does not show is a picture for the card alone:
  // uploaded, written with the post's images, its alt the post's title.
  const shareShown = m.shareImage !== null && shown.indexOf(m.shareImage) >= 0;
  if (m.shareImage !== null && PICTURE_NAME.test(m.shareImage) && !shareShown) {
    if (!Object.prototype.hasOwnProperty.call(uploaded, m.shareImage))
      problems.push({ line: fm.fields.share_image ? fm.fields.share_image.line : 1, message: `the share image ${m.shareImage} is not uploaded` });
    shown.push(m.shareImage);
  }
  // The mood image is drawn behind the page, not shown in it: uploaded, and written with the post's images.
  if (m.moodImage !== null && PICTURE_NAME.test(m.moodImage)) {
    if (!Object.prototype.hasOwnProperty.call(uploaded, m.moodImage))
      problems.push({ line: fm.fields.mood_image ? fm.fields.mood_image.line : 1, message: `the mood image ${m.moodImage} is not uploaded` });
    if (shown.indexOf(m.moodImage) < 0) shown.push(m.moodImage);
  }
  // each problem once (a paragraph's two HTML tags are one problem), in line order
  const unique = problems.filter((p, k) => problems.findIndex((q) => q.line === p.line && q.message === p.message) === k);
  problems.length = 0;
  problems.push(...unique.sort((a, b) => a.line - b.line));
  const result = { meta: m, problems, images: shown, sections: ids, xml: null };
  if (problems.length) return result;
  const author = opts.author || { name: 'tinyactors', src: '../images/tinyactors.png', href: 'https://github.com/tinyactors-dev' };
  result.xml = [
    '<?xml version="1.0" encoding="UTF-8"?>',
    `<!-- Generated from ${m.slug}.md by tinyactors-support (lib/news/). Do not edit: publish the note again. -->`,
    `<page xmlns="${NAMESPACE}" id="news-${m.slug}" path="/news/${m.slug}/">`,
    `  <title>${escapeXML(m.title)}</title>`,
    `  <description>${escapeXML(m.description)}</description>`,
    `  <purpose kind="${m.kind}" for="${opts.audiences || AUDIENCES}"/>`,
    ...(m.shareImage ? [`  <share src="../images/news/${m.slug}/${m.shareImage}"${shareShown ? '' : ` alt="${escapeXML(m.title)}"`}/>`] : []),
    ...(m.moodImage ? [`  <mood src="../images/news/${m.slug}/${m.moodImage}"/>`] : []),
    '  <hero>',
    `    <headline>${inline(m.title, 1, [], { em: true, code: true })}</headline>`,
    `    <lede>${lede}</lede>`,
    `    <author src="${escapeXML(author.src)}" href="${escapeXML(author.href)}">${escapeXML(author.name)}</author>`,
    `    <published>${opts.date || '1970-01-01'}</published>`,
    '  </hero>',
    ...sections.flatMap((x) => [`  <section id="${x.id}">`, `    <heading>${x.heading}</heading>`, ...x.blocks.map((y) => `    ${y}`), '  </section>']),
    '</page>',
    '',
  ].join('\n');
  return result;
}
