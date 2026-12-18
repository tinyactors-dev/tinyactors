// The memory calculator's page: a slider for the number of actors and a
// switch for whether each has handled an event; it shows what they take in
// the core and on QuickJS, in the largest unit they reach and in exact
// bytes, and each part as whole records, pages, blocks and arenas.
// costs.mjs works every number out; this module only draws them.
import { core, quickjs, inUnits, exactly } from './costs.mjs';

const LEAST = 1000;
const MOST = 8_388_606; // the most actors a host holds (maxActors)
const STEPS = 400;

/** The slider's position as a number of actors: a log scale, two significant digits. */
function actorsAt(position) {
  const raw = 10 ** (Math.log10(LEAST) + (position / STEPS) * (Math.log10(MOST) - Math.log10(LEAST)));
  const magnitude = 10 ** Math.max(0, Math.floor(Math.log10(raw)) - 1);
  return Math.min(MOST, Math.max(LEAST, Math.round(raw / magnitude) * magnitude));
}
const positionOf = (actors) => Math.round(((Math.log10(actors) - Math.log10(LEAST)) / (Math.log10(MOST) - Math.log10(LEAST))) * STEPS);

export async function mount(root) {
  injectStyle();
  const app = el('div', { class: 'memcalc' });
  root.append(app);
  let costs;
  try {
    const response = await fetch(new URL('./costs.json', import.meta.url));
    if (!response.ok) throw new Error(`costs.json: ${response.status}`);
    costs = await response.json();
  } catch (error) {
    app.append(el('p', { class: 'memcalc__empty' }, `The calculator did not load: ${error.message}`));
    return;
  }

  const slider = el('input', { type: 'range', id: 'memcalc-actors', class: 'memcalc__slider', min: 0, max: STEPS, step: 1,
    value: positionOf(1_000_000), 'aria-describedby': 'memcalc-count' });
  const count = el('output', { id: 'memcalc-count', class: 'memcalc__count', for: 'memcalc-actors' });
  const handled = el('input', { type: 'checkbox', id: 'memcalc-handled' });
  const figures = el('div', { class: 'memcalc__figures', 'aria-live': 'polite' });
  const coreTable = el('table', { class: 'memcalc__table' });
  const quickjsTable = el('table', { class: 'memcalc__table' });
  app.append(
    el('div', { class: 'memcalc__controls' },
      el('label', { class: 'memcalc__label', for: 'memcalc-actors' }, 'Actors'), count, slider,
      el('label', { class: 'memcalc__switch' }, handled, ' Each has handled an event with {"text": "hello"}')),
    figures,
    el('h4', {}, 'In the core'), coreTable,
    el('h4', {}, 'On QuickJS'), quickjsTable,
    el('p', { class: 'memcalc__note' },
      `For ${costs.chart}. On the "node" datamodel an actor's variables are in the JavaScript engine's heap instead, which only a measurement sees.`));

  function render() {
    const actors = actorsAt(Number(slider.value));
    const inCore = core(costs, actors);
    const onQuickJS = quickjs(costs, actors, { handled: handled.checked });
    count.textContent = actors.toLocaleString('en');
    slider.setAttribute('aria-valuetext', `${actors.toLocaleString('en')} actors`);
    figures.replaceChildren(
      figure('In the core', inCore.total), figure('On QuickJS', onQuickJS.total), figure('Together', inCore.total + onQuickJS.total));
    const coreColumns = ['part', 'rule', 'bytes'];
    coreTable.replaceChildren(
      el('thead', {}, row('th', coreColumns, ['Part', 'Made of', 'Bytes'])),
      el('tbody', {}, inCore.parts.map(({ part, rule, bytes }) => row('td', coreColumns, [part, rule.replace(/ B\b/g, ' B'), exactly(bytes)]))));
    const quickjsColumns = ['block', 'holds', 'blocks', 'arenas', 'bytes'];
    quickjsTable.replaceChildren(
      el('thead', {}, row('th', quickjsColumns, ['Block', 'Holds', 'Blocks', 'Arenas', 'Bytes'])),
      el('tbody', {}, onQuickJS.classes.map(({ block, perArena, arena, blocks, arenas, bytes, parts }) =>
        row('td', quickjsColumns, [`${block} B, ${perArena} to a ${arena} B arena`, parts.join(', '), blocks.toLocaleString('en'),
          arenas.toLocaleString('en'), exactly(bytes)]))));
  }
  slider.addEventListener('input', render);
  handled.addEventListener('change', render);
  render();
}

function figure(title, bytes) {
  return el('div', { class: 'memcalc__figure' },
    el('span', { class: 'memcalc__title' }, title),
    el('span', { class: 'memcalc__value' }, inUnits(bytes)),
    el('span', { class: 'memcalc__exact' }, exactly(bytes)));
}

/** A row whose cells carry their column's name, so the narrow layout can place each one. */
function row(cell, columns, values) {
  return el('tr', {}, values.map((value, i) => el(cell, { class: `memcalc__${columns[i]}` }, value)));
}

function el(tag, attributes = {}, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(attributes)) if (value !== null && value !== undefined) node.setAttribute(key, value);
  for (const child of children.flat()) if (child !== null && child !== undefined && child !== false && child !== '') node.append(child);
  return node;
}

function injectStyle() {
  if (document.querySelector('#memcalc-style')) return;
  const style = el('style', { id: 'memcalc-style' });
  style.textContent = `
.memcalc { background: var(--surface-1); border: 1px solid var(--border-1); border-radius: 2px; padding: var(--space-4, 16px);
  color: var(--fg-1); font-family: var(--font-sans, system-ui); font-size: 14px; font-variant-numeric: tabular-nums lining-nums; }
.memcalc__controls { display: grid; grid-template-columns: auto 1fr; align-items: center; gap: var(--space-2, 8px) var(--space-3, 12px); }
.memcalc__label { font: 500 11px/1.4 var(--font-mono, monospace); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); }
.memcalc__count { font: 600 20px/1.3 var(--font-mono, monospace); }
.memcalc__slider { grid-column: 1 / -1; width: 100%; accent-color: var(--accent, currentColor); }
.memcalc__switch { grid-column: 1 / -1; display: flex; gap: 8px; align-items: center; color: var(--fg-2); cursor: pointer; }
.memcalc__slider:focus-visible, .memcalc__switch input:focus-visible { outline: 2px solid var(--focus-ring); outline-offset: 2px; }
.memcalc__figures { display: grid; grid-template-columns: repeat(auto-fit, minmax(160px, 1fr)); gap: var(--space-3, 12px); margin: var(--space-4, 16px) 0; }
.memcalc__figure { display: flex; flex-direction: column; gap: 2px; padding: var(--space-3, 12px); background: var(--bg-sunken); border: 1px solid var(--border-1); }
.memcalc__title { font: 500 11px/1.4 var(--font-mono, monospace); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); }
.memcalc__value { font: 600 24px/1.2 var(--font-mono, monospace); }
.memcalc__exact { font: 12px var(--font-mono, monospace); color: var(--fg-3); }
.memcalc h4 { margin: var(--space-4, 16px) 0 var(--space-2, 8px); font: 500 11px/1.4 var(--font-mono, monospace); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); }
.memcalc__table { width: 100%; border-collapse: collapse; font-size: 13px; }
.memcalc__table th, .memcalc__table td { text-align: left; padding: 4px 12px 4px 0; border-bottom: 1px solid var(--border-1); vertical-align: top; }
.memcalc__table th { font-weight: 500; color: var(--fg-3); }
.memcalc__table :is(.memcalc__blocks, .memcalc__arenas, .memcalc__bytes) { text-align: right; white-space: nowrap; }
.memcalc__table .memcalc__bytes { padding-right: 0; }
.memcalc__note, .memcalc__empty { margin: var(--space-3, 12px) 0 0; color: var(--fg-3); font-size: 12px; }
.memcalc__slider { height: 32px; margin: 0; }

/* Narrow: the figures become rows, and each table row a small card. */
.memcalc { container: memcalc / inline-size; }
@container memcalc (max-width: 600px) {
  .memcalc__figures { grid-template-columns: 1fr; gap: 0; }
  .memcalc__figure { display: grid; grid-template-columns: 1fr auto; align-items: baseline; gap: 0 12px; border-top-width: 0; }
  .memcalc__figure:first-child { border-top-width: 1px; }
  .memcalc__value { grid-row: span 2; font-size: 20px; text-align: right; }
  .memcalc__table thead { display: none; }
  .memcalc__table, .memcalc__table tbody { display: block; }
  .memcalc__table tr { display: flex; flex-wrap: wrap; align-items: baseline; gap: 2px 12px; padding: 8px 0; border-bottom: 1px solid var(--border-1); }
  .memcalc__table td { padding: 0; border: 0; }
  .memcalc__table :is(.memcalc__part, .memcalc__block) { flex: 1; font-weight: 500; }
  .memcalc__table .memcalc__bytes { order: 1; }
  .memcalc__table :is(.memcalc__rule, .memcalc__holds) { order: 2; flex-basis: 100%; color: var(--fg-2); }
  .memcalc__table :is(.memcalc__blocks, .memcalc__arenas) { order: 3; color: var(--fg-3); }
  .memcalc__table .memcalc__blocks::after { content: " blocks"; }
  .memcalc__table .memcalc__arenas::after { content: " arenas"; }
}
`;
  document.head.append(style);
}
