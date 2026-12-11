// The image browser on /docs/anatomy/: a real tinyscript image, opened
// section by section. A strip draws the image to scale; the list beside
// it names each region with its size; the selected one shows what it
// says (decoded by image.mjs), its bytes with each field marked, and the
// C that writes, reads and uses it (sections.xml, read from tinyscript's
// sources at the pinned commit). Deep links: #checkout/tinyscript.abi.

import '/assets/components/source.mjs';
import { decode, hex } from './image.mjs';

const REPOSITORY = 'https://github.com/tinyactors-dev/tinyactors';
const START = 'checkout/tinyscript.abi';
const BYTES_SHOWN = 512; // the bytes drawn before "Show all"
const ROWS_SHOWN = 60; // the rows of a table drawn before "Show all"
const OPEN_LINES = 30; // an excerpt this short is open from the start
const SECTIONS_NS = 'https://tinyscript.tinyactors.dev/ns/sections';
const number = new Intl.NumberFormat('en');
const ROLES = { write: 'Written by', read: 'Read by', use: 'Used by' };
const KINDS = { always: 'in every image', 'when-used': 'when the program uses it', debug: 'in debug images' };

function el(tag, attributes = {}, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(attributes)) if (value !== null && value !== undefined && value !== false) node.setAttribute(key, value);
  for (const child of children.flat()) if (child !== null && child !== undefined && child !== false && child !== '') node.append(child);
  return node;
}

// sections.xml: the images, and per region what it holds and its code.
function readSections(text) {
  const doc = new DOMParser().parseFromString(text, 'application/xml');
  const all = (node, name) => [...node.getElementsByTagNameNS(SECTIONS_NS, name)];
  const root = doc.documentElement;
  return {
    pin: root.getAttribute('pin'),
    images: all(root, 'image').map((image) => ({ file: image.getAttribute('file'), source: image.getAttribute('source') })),
    regions: new Map(all(root, 'section').map((section) => [section.getAttribute('name'), {
      kind: section.getAttribute('kind'),
      detail: section.getAttribute('detail'),
      when: section.getAttribute('when'),
      holds: all(section, 'holds')[0]?.textContent ?? '',
      code: all(section, 'code').map((code) => ({
        role: code.getAttribute('role'), file: code.getAttribute('file'), fn: code.getAttribute('function'),
        line: Number(code.getAttribute('line')), text: code.textContent,
      })),
    }])),
  };
}

export async function mount(root) {
  injectStyle();
  const app = el('div', { class: 'anatomy' });
  root.append(app);
  let notes;
  try {
    const response = await fetch(new URL('./sections.xml', import.meta.url));
    if (!response.ok) throw new Error(`sections.xml: ${response.status}`);
    notes = readSections(await response.text());
  } catch (error) {
    app.append(el('p', { class: 'anatomy__empty' }, `The browser did not load: ${error.message}`));
    return;
  }
  const decoded = new Map();
  const open = async (file) => {
    if (!decoded.has(file)) decoded.set(file, fetch(new URL(`./${file}`, import.meta.url))
      .then((response) => { if (!response.ok) throw new Error(`${file}: ${response.status}`); return response.arrayBuffer(); })
      .then((buffer) => decode(new Uint8Array(buffer))));
    return decoded.get(file);
  };
  const stem = (file) => file.replace(/\.wasm$/, '');

  const pickButtons = notes.images.map((image) => {
    const id = stem(image.file);
    const btn = el('button', {
      type: 'button',
      class: 'anatomy__pick',
      'data-image': id,
      'aria-pressed': 'false',
    }, image.file);
    btn.addEventListener('click', () => { location.hash = `${id}/${current?.name ?? 'header'}`; });
    return btn;
  });
  const program = el('a', { class: 'anatomy__program' });
  const strip = el('div', { class: 'anatomy__strip', role: 'list', 'aria-label': 'The image to scale' });
  const list = el('ul', { class: 'anatomy__list', 'aria-label': 'Regions' });
  const main = el('section', { class: 'anatomy__main', 'aria-live': 'polite', tabindex: '-1' });
  const tip = el('div', { class: 'anatomy__tip', role: 'tooltip', hidden: '' });
  app.append(
    el('div', { class: 'anatomy__bar' },
      el('div', { class: 'anatomy__picks', role: 'group', 'aria-label': 'Compiled image' },
        el('span', { class: 'anatomy__picks-label' }, 'Image:'),
        ...pickButtons,
      ),
      program),
    strip,
    el('div', { class: 'anatomy__body' }, el('nav', { class: 'anatomy__side', 'aria-label': 'Regions' }, list), main),
    el('p', { class: 'anatomy__meta' }, `Compiled with tinyscript build -g at commit ${notes.pin.slice(0, 10)} · C excerpts read from the same commit`),
    tip);

  let shown = null; // the image drawn in the strip and list
  let current = null;

  const sourceURL = ({ file, line, text }) => `${REPOSITORY}/blob/${notes.pin}/tinyscript/${file}#L${line}-L${line + text.split('\n').length - 1}`;

  async function route() {
    hideTip();
    const hash = decodeURIComponent(location.hash.slice(1));
    let [image, name] = /^[a-z0-9-]+\/./.test(hash) ? [hash.slice(0, hash.indexOf('/')), hash.slice(hash.indexOf('/') + 1)] : START.split(/\/(.*)/);
    if (!notes.images.some((i) => stem(i.file) === image)) [image, name] = START.split(/\/(.*)/);
    let parsed;
    try {
      parsed = await open(`${image}.wasm`);
    } catch (error) {
      main.replaceChildren(el('p', { class: 'anatomy__empty' }, `The image did not load: ${error.message}`));
      return;
    }
    if (shown !== image) drawImage(image, parsed);
    const section = parsed.sections.find((s) => s.name === name) ?? parsed.sections.find((s) => s.name === 'tinyscript.abi') ?? parsed.sections[0];
    current = section;
    for (const node of app.querySelectorAll('[data-region]')) node.classList.toggle('is-current', node.dataset.region === section.name);
    showSection(image, parsed, section);
  }

  function drawImage(image, parsed) {
    shown = image;
    for (const btn of pickButtons) {
      const active = btn.dataset.image === image;
      btn.classList.toggle('anatomy__pick--active', active);
      btn.setAttribute('aria-pressed', active ? 'true' : 'false');
    }
    const info = notes.images.find((i) => stem(i.file) === image);
    const isSite = info.source.startsWith('website/');
    program.href = `${REPOSITORY}/tree/${isSite ? 'main' : notes.pin}/${info.source}`;
    program.textContent = `${number.format(parsed.size)} bytes · ${parsed.sections.length} regions · view source →`;
    strip.replaceChildren(...parsed.sections.map((section) => {
      const bytes = section.end - section.start;
      const kind = notes.regions.get(section.name)?.kind ?? 'always';
      const part = el('a', {
        class: `anatomy__part anatomy__part--${kind}`, role: 'listitem', href: `#${image}/${section.name}`, 'data-region': section.name,
        style: `flex: ${bytes} 1 0`, 'aria-label': `${section.name}, ${bytes} bytes`,
      }, bytes / parsed.size > 0.06 ? el('span', {}, section.name.replace('tinyscript.', '.')) : '');
      part.addEventListener('pointerenter', () => showTip(part, [section.name, `${number.format(bytes)} bytes at ${number.format(section.start)}`]));
      part.addEventListener('pointerleave', hideTip);
      return part;
    }));
    list.replaceChildren(...parsed.sections.map((section) => {
      const kind = notes.regions.get(section.name)?.kind ?? 'always';
      return el('li', {}, el('a', { href: `#${image}/${section.name}`, class: 'anatomy__item', 'data-region': section.name },
        el('span', { class: `anatomy__dot anatomy__dot--${kind}`, 'aria-hidden': 'true' }),
        el('span', { class: 'anatomy__item-name' }, section.name),
        el('span', { class: 'anatomy__count' }, number.format(section.end - section.start))));
    }));
  }

  function showSection(image, parsed, section) {
    const note = notes.regions.get(section.name);
    const bytes = section.end - section.start;
    const head = el('header', { class: 'anatomy__head' },
      el('h3', { class: 'anatomy__name' }, section.name),
      el('p', { class: 'anatomy__facts' },
        note ? el('span', { class: `ta-badge anatomy__badge anatomy__badge--${note.kind}` }, KINDS[note.kind]) : '',
        ` ${section.id === null ? 'the first 8 bytes' : section.id === 0 ? 'custom section' : `section ${section.id}`} · ${number.format(bytes)} bytes at offset ${number.format(section.start)} (0x${hex(section.start, 4)})`));
    const parts = [head];
    if (note) parts.push(el('p', { class: 'anatomy__holds' }, note.holds));
    if (note?.when) parts.push(el('p', { class: 'anatomy__when' }, 'Written when ', el('code', {}, note.when)));
    if (section.error) parts.push(el('p', { class: 'anatomy__empty' }, `Not decoded past ${section.error}`));
    if (section.rows.length) parts.push(el('h4', {}, 'What it says'), table(section));
    parts.push(el('h4', {}, 'Its bytes'), bytesView(parsed, section));
    for (const role of ['write', 'read', 'use']) {
      const code = note?.code.filter((c) => c.role === role) ?? [];
      if (code.length) parts.push(el('h4', {}, ROLES[role]), ...code.map((c) => excerpt(c, role !== 'use' && c.text.split('\n').length <= OPEN_LINES)));
    }
    if (section.name.startsWith('tinyscript.') && !note?.code.some((c) => c.role === 'use'))
      parts.push(el('p', { class: 'anatomy__muted' }, 'Nothing outside the reader reads what it keeps from the module.'));
    main.replaceChildren(...parts);
  }

  function table(section) {
    const wrap = el('div', { class: 'anatomy__scroll' });
    const draw = (limit) => {
      const rows = section.rows.slice(0, limit);
      wrap.replaceChildren(el('table', { class: 'anatomy__table' },
        el('thead', {}, el('tr', {}, ...section.columns.map((c) => el('th', { scope: 'col' }, c)))),
        el('tbody', {}, ...rows.map((row) => el('tr', {}, ...row.map((cell) => el('td', {}, String(cell))))))));
      if (section.rows.length > limit) {
        const more = el('button', { type: 'button', class: 'ta-btn ta-btn--sm ta-btn--ghost' }, `Show all ${number.format(section.rows.length)} rows`);
        more.addEventListener('click', () => draw(Infinity));
        wrap.append(more);
      }
    };
    draw(ROWS_SHOWN);
    return wrap;
  }

  // The bytes, 16 to a row, each field's bytes in a run of its own tone; a
  // field hovered or focused, in the dump or the list, lights up in both.
  function bytesView(parsed, section) {
    const wrap = el('div', { class: 'anatomy__bytes' });
    const image = parsed.bytes;
    const draw = (limit) => {
      const end = Math.min(section.end, section.start + limit);
      const dump = el('div', { class: 'anatomy__dump', role: 'group', 'aria-label': `${section.name}'s bytes` });
      const fields = section.fields.filter((f) => f.start < end);
      const owner = new Map();
      fields.forEach((field, i) => { for (let at = field.start; at < Math.min(field.end, end); at++) owner.set(at, i); });
      const cells = new Map();
      for (let row = section.start - (section.start % 16); row < end; row += 16) {
        const line = el('div', { class: 'anatomy__row' }, el('span', { class: 'anatomy__offset' }, hex(row, 5)));
        for (let at = row; at < row + 16; at++) {
          if (at < section.start || at >= end) { line.append(el('span', { class: 'anatomy__byte anatomy__byte--out' }, '  ')); continue; }
          const i = owner.get(at);
          const cell = el('span', { class: `anatomy__byte anatomy__byte--${i === undefined ? 'none' : i % 2 ? 'odd' : 'even'}`, 'data-field': i ?? '' }, hex(image[at]));
          if (i !== undefined) {
            if (!cells.has(i)) cells.set(i, []);
            cells.get(i).push(cell);
          }
          line.append(cell);
        }
        dump.append(line);
      }
      const listing = el('ol', { class: 'anatomy__fields' }, ...fields.map((field, i) => el('li', { 'data-field': i, tabindex: '0' },
        el('span', { class: 'anatomy__at' }, `+${field.start - section.start}`),
        el('span', { class: 'anatomy__label' }, field.label),
        el('span', { class: 'anatomy__value' }, String(field.value)))));
      const light = (i, on) => {
        for (const cell of cells.get(i) ?? []) cell.classList.toggle('is-lit', on);
        listing.querySelector(`[data-field="${i}"]`)?.classList.toggle('is-lit', on);
      };
      const hover = (event) => {
        const target = event.target.closest('[data-field]');
        if (!target || target.dataset.field === '') return;
        const i = Number(target.dataset.field);
        light(i, event.type === 'pointerover' || event.type === 'focusin');
        if (target.classList.contains('anatomy__byte') && event.type === 'pointerover') {
          showTip(target, [fields[i].label, String(fields[i].value), `${fields[i].end - fields[i].start} byte${fields[i].end - fields[i].start === 1 ? '' : 's'} at +${fields[i].start - section.start}`]);
        }
        if (event.type === 'pointerout') hideTip();
      };
      for (const node of [dump, listing]) for (const type of ['pointerover', 'pointerout', 'focusin', 'focusout']) node.addEventListener(type, hover);
      wrap.replaceChildren(el('div', { class: 'anatomy__columns' }, dump, listing));
      if (section.end > end) {
        const more = el('button', { type: 'button', class: 'ta-btn ta-btn--sm ta-btn--ghost' }, `Show all ${number.format(section.end - section.start)} bytes`);
        more.addEventListener('click', () => draw(Infinity));
        wrap.append(more);
      }
    };
    draw(BYTES_SHOWN);
    return wrap;
  }

  // An excerpt of tinyscript's C as the kit's syntax-highlighted <ta-source>
  // block, its lines numbered as in the file, which the heading links to.
  function excerpt(code, opened) {
    const lines = code.text.split('\n');
    const viewer = el('ta-source', { lines: '' });
    viewer.setFiles([{
      name: `${code.file}${code.fn ? ` · ${code.fn}` : ''}`,
      language: 'c',
      code: code.text,
      startLine: code.line,
      href: sourceURL(code),
      hrefLabel: `line ${code.line} at ${notes.pin.slice(0, 8)}`,
    }], { lines: true });
    return el('details', { class: 'anatomy__code', open: opened ? '' : null },
      el('summary', {}, el('code', {}, code.fn ?? ''), ` ${code.file}:${code.line}`, el('span', { class: 'anatomy__count' }, ` ${lines.length} line${lines.length === 1 ? '' : 's'}`)),
      viewer);
  }

  function showTip(target, lines) {
    tip.replaceChildren(...lines.map((line, i) => el(i ? 'span' : 'strong', {}, line)));
    tip.hidden = false;
    const box = target.getBoundingClientRect();
    const host = app.getBoundingClientRect();
    const width = tip.offsetWidth;
    tip.style.left = `${Math.max(0, Math.min(box.left - host.left + box.width / 2 - width / 2, host.width - width))}px`;
    tip.style.top = `${box.bottom - host.top + 6}px`;
  }
  function hideTip() { tip.hidden = true; }

  window.addEventListener('hashchange', () => { if (app.isConnected) route(); });
  await route();
}

function injectStyle() {
  if (document.querySelector('#anatomy-style')) return;
  const style = el('style', { id: 'anatomy-style' });
  style.textContent = `
.anatomy { position: relative; display: grid; grid-template-columns: minmax(0, 1fr); gap: 14px; min-width: 0; background: var(--surface-1); border: 1px solid var(--border-1); border-radius: 12px;
  padding: 16px; color: var(--fg-1); font-family: var(--font-sans, system-ui); font-size: 14px; }
.anatomy a { color: var(--accent); text-decoration: none; }
.anatomy a:hover { text-decoration: underline; }
.anatomy a:focus-visible, .anatomy [tabindex]:focus-visible, .anatomy summary:focus-visible, .anatomy button:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; }
.anatomy__bar { display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 10px 14px; }
.anatomy__picks { display: flex; flex-wrap: wrap; align-items: center; gap: 6px; }
.anatomy__picks-label { font: 500 12px/1.2 var(--font-sans); color: var(--fg-3); margin-right: 2px; }
.anatomy__pick {
  padding: 5px 12px; border: 1px solid var(--border-1); border-radius: 999px;
  background: var(--surface-0); color: var(--fg-2); font: 500 12.5px/1.2 var(--font-mono, monospace);
  cursor: pointer; transition: border-color 140ms ease, background-color 140ms ease, color 140ms ease;
}
.anatomy__pick:hover { border-color: var(--border-2); background: var(--surface-2); color: var(--fg-1); }
.anatomy__pick--active { background: var(--accent); border-color: var(--accent); color: var(--fg-on-accent); }
.anatomy__pick--active:hover { background: var(--accent); border-color: var(--accent); color: var(--fg-on-accent); }
.anatomy__program { font: 500 12.5px/1.3 var(--font-mono, monospace); color: var(--accent); }
.anatomy__strip { display: flex; gap: 1px; height: 38px; border: 1px solid var(--border-2); border-radius: 8px; overflow: hidden; background: var(--border-1); }
.anatomy__part { min-width: 4px; display: flex; align-items: center; justify-content: center; overflow: hidden; background: var(--cell-bg); color: var(--cell-fg) !important;
  font: 500 11px var(--font-mono, monospace); white-space: nowrap; text-decoration: none !important; }
.anatomy__part span { overflow: hidden; text-overflow: ellipsis; padding: 0 5px; }
.anatomy__part:hover { filter: brightness(0.95); }
.anatomy__part.is-current { outline: 2px solid var(--accent); outline-offset: -2px; z-index: 1; }
.anatomy__part--always, .anatomy__dot--always, .anatomy__badge--always { --cell-bg: var(--state-running-bg); --cell-fg: var(--state-running); }
.anatomy__part--when-used, .anatomy__dot--when-used, .anatomy__badge--when-used { --cell-bg: var(--state-waiting-bg); --cell-fg: var(--state-waiting); }
.anatomy__part--debug, .anatomy__dot--debug, .anatomy__badge--debug { --cell-bg: var(--surface-2); --cell-fg: var(--fg-2); }
.anatomy__body { display: grid; grid-template-columns: 244px minmax(0, 1fr); gap: 18px; min-height: 520px; }
.anatomy__side { border-right: 1px solid var(--border-1); padding-right: 12px; }
.anatomy__list { list-style: none; margin: 0; padding: 0; display: flex; flex-direction: column; gap: 2px; }
.anatomy__item { display: grid; grid-template-columns: 10px minmax(0, 1fr) auto; align-items: center; gap: 8px; min-height: 30px; padding: 0 9px; border-radius: 6px;
  color: var(--fg-2) !important; font: 12.5px var(--font-mono, monospace); text-decoration: none !important; }
.anatomy__item:hover { background: var(--surface-2); color: var(--fg-1) !important; }
.anatomy__item.is-current { background: color-mix(in srgb, var(--accent) 11%, var(--surface-0)); color: var(--fg-1) !important; font-weight: 600; box-shadow: inset 3px 0 0 var(--accent); }
.anatomy__item-name { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.anatomy__dot { width: 9px; height: 9px; border-radius: 2px; border: 1px solid var(--cell-fg); background: var(--cell-bg); }
.anatomy__count { color: var(--fg-3); font: 11px var(--font-mono, monospace); font-variant-numeric: tabular-nums; }
.anatomy__main { min-width: 0; outline: none; }
.anatomy__head { margin-bottom: 10px; }
.anatomy__name { margin: 0; font: 600 20px/1.25 var(--font-mono, monospace); color: var(--fg-1); overflow-wrap: anywhere; }
.anatomy__facts { margin: 5px 0 0; color: var(--fg-2); font-size: 13px; display: flex; flex-wrap: wrap; align-items: center; gap: 6px; }
.anatomy__badge { background: var(--cell-bg); color: var(--cell-fg); border-color: var(--cell-fg); border-radius: 999px; }
.anatomy__holds { margin: 8px 0; max-width: 72ch; font-size: 14.5px; color: var(--fg-2); line-height: 1.55; }
.anatomy__when { margin: 0 0 8px; color: var(--fg-2); font-size: 13px; }
.anatomy__when code, .anatomy__code summary code { font: 12px var(--font-mono, monospace); border: 0; background: var(--surface-0); padding: 1px 5px; border-radius: 4px; }
.anatomy h4 { margin: 18px 0 8px; font: 600 13px/1.3 var(--font-sans); color: var(--fg-1); }
.anatomy__scroll { overflow-x: auto; border: 1px solid var(--border-1); border-radius: 8px; background: var(--surface-0); }
.anatomy__table { width: 100%; border-collapse: collapse; font: 12.5px var(--font-mono, monospace); }
.anatomy__table th { text-align: left; font: 600 11.5px var(--font-sans); color: var(--fg-2); padding: 8px 12px; border-bottom: 1px solid var(--border-1); background: var(--surface-1); }
.anatomy__table td { padding: 6px 12px; border-bottom: 1px solid var(--border-1); white-space: nowrap; color: var(--fg-1); }
.anatomy__table tbody tr:last-child td { border-bottom: 0; }
.anatomy__columns { display: grid; grid-template-columns: max-content minmax(0, 1fr); gap: 14px; align-items: start; }
.anatomy__dump { font: 12px/20px var(--font-mono, monospace); background: var(--surface-0); border: 1px solid var(--border-1); border-radius: 8px; padding: 8px 10px; max-height: 420px; overflow: auto; }
.anatomy__row { display: flex; gap: 0; white-space: pre; }
.anatomy__offset { color: var(--fg-3); margin-right: 10px; }
.anatomy__byte { padding: 0 3px; border-radius: 2px; }
.anatomy__byte--even { background: color-mix(in srgb, var(--accent) 10%, transparent); }
.anatomy__byte--odd { background: color-mix(in srgb, var(--state-waiting) 14%, transparent); }
.anatomy__byte--none { color: var(--fg-3); }
.anatomy__byte--out { visibility: hidden; }
.anatomy__byte.is-lit { background: var(--accent); color: var(--accent-contrast, #fff); }
.anatomy__fields { list-style: none; margin: 0; padding: 0; max-height: 420px; overflow: auto; font: 12px var(--font-mono, monospace); border: 1px solid var(--border-1); border-radius: 8px; background: var(--surface-0); }
.anatomy__fields li { display: grid; grid-template-columns: 44px minmax(0, 1fr) minmax(0, 1.2fr); gap: 8px; padding: 4px 10px; border-bottom: 1px solid var(--border-1); }
.anatomy__fields li:last-child { border-bottom: 0; }
.anatomy__fields li.is-lit { background: color-mix(in srgb, var(--accent) 11%, var(--surface-0)); }
.anatomy__at { color: var(--fg-3); text-align: right; }
.anatomy__label { color: var(--fg-2); overflow-wrap: anywhere; }
.anatomy__value { color: var(--fg-1); overflow-wrap: anywhere; }
.anatomy__code { margin: 0 0 8px; }
.anatomy__code summary { cursor: pointer; padding: 5px 0; font-size: 13px; color: var(--fg-2); }
.anatomy__code .ta-code { margin-top: 6px; }
.anatomy__code .ta-code__head { justify-content: space-between; gap: 12px; }
.anatomy__code pre { margin: 0; max-height: 480px; overflow: auto; }
.anatomy__source { font: 11px var(--font-mono, monospace); color: var(--code-muted) !important; }
.anatomy__muted { color: var(--fg-3); font-size: 13px; }
.anatomy__meta { margin: 0; padding-top: 8px; border-top: 1px solid var(--border-1); color: var(--fg-3); font: 11.5px var(--font-mono, monospace); }
.anatomy__empty { color: var(--state-error); }
.anatomy__tip { position: absolute; z-index: 10; display: grid; gap: 2px; max-width: 320px; padding: 7px 10px; background: var(--surface-1); border: 1px solid var(--border-2);
  border-radius: 8px; box-shadow: var(--shadow-pop, 0 4px 12px rgba(0,0,0,.15)); font: 12px var(--font-mono, monospace); pointer-events: none; }
.anatomy__tip[hidden] { display: none; }
.anatomy__tip span { color: var(--fg-2); }
@media (max-width: 820px) {
  .anatomy { padding: 12px; }
  .anatomy__body { grid-template-columns: minmax(0, 1fr); min-height: 0; }
  .anatomy__side { border-right: 0; padding-right: 0; border-bottom: 1px solid var(--border-1); padding-bottom: 10px; }
  .anatomy__list { display: grid; grid-template-columns: repeat(auto-fill, minmax(220px, 1fr)); max-height: 240px; overflow-y: auto; }
  .anatomy__columns { grid-template-columns: minmax(0, 1fr); }
}
@media (max-width: 560px) {
  .anatomy__list { grid-template-columns: minmax(0, 1fr); }
}
`;
  document.head.append(style);
}
