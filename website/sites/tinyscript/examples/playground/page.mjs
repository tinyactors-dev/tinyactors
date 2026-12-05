// The playground on /playground/: pick one of tinyscript's benchmark
// workloads or edit it, run its main() in tinyscript, quickjs-ng and
// quickjs-wasi (plus djs or Psychoscript if the reader adds one), and
// compare with what mise run bench:report measured natively on the same
// program. The engines are engines.mjs, which main.mjs runs in Node.js.

import { engines } from './engines.mjs';
import { median } from './bench.mjs';

const DEADLINE = 5000;
const milliseconds = new Intl.NumberFormat('en-US', { maximumFractionDigits: 2, minimumFractionDigits: 2 });

function element(tag, attributes = {}, ...children) {
  const node = document.createElement(tag);
  for (const [name, value] of Object.entries(attributes)) node.setAttribute(name, value);
  node.append(...children);
  return node;
}

function formatResult(value) {
  if (value === undefined) return 'undefined';
  if (typeof value === 'bigint') return `${value}n`;
  return JSON.stringify(value);
}

const nextFrame = () => new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve)));

// The kit's comparison bars (style/bars.css): lengths and a ratio, the
// first bar the subject.
function bars(names, values, label) {
  const largest = Math.max(...values);
  const times = values[1] / values[0];
  return element('div', { class: `comparison__row${times >= 1 ? '' : ' comparison__row--lost'}` },
    element('span', { class: 'comparison__label' }, label),
    element('span', { class: 'comparison__verdict' }, `${(times >= 1 ? times : 1 / times).toFixed(1)}× ${times >= 1 ? 'faster' : 'slower'} than ${names[1]}`),
    element('span', { class: 'comparison__bars' },
      ...values.map((value, i) => element('span', {
        class: `comparison__bar comparison__bar--${i + 1}`, style: `width: ${(100 * value / largest).toFixed(2)}%`,
        role: 'img', 'aria-label': `${names[i]}: ${Math.round(100 * value / largest)}% of the longest`,
      }))));
}

function legend(names) {
  return element('ul', { class: 'comparison__legend', role: 'list' },
    ...names.map((name, i) => element('li', { class: `comparison__key comparison__key--${i + 1}` }, name)));
}

export async function mount(root) {
  const { workloads } = await (await fetch(new URL('./workloads.json', import.meta.url))).json();
  let wasiBytes;
  let tinyscriptBytes;
  const loadWASI = () => (wasiBytes ??= fetch(import.meta.resolve('quickjs-wasi/quickjs.wasm')).then((response) => response.arrayBuffer()));
  const loadTinyscript = () => (tinyscriptBytes ??= fetch(new URL('./tinyscript.wasm', import.meta.url)).then((response) => {
    if (!response.ok) throw new Error(`tinyscript.wasm: HTTP ${response.status}`);
    return response.arrayBuffer();
  }));
  const made = new Map();
  const engine = (spec) => {
    if (!made.has(spec.id)) {
      const assets = spec.id === 'tinyscript'
        ? loadTinyscript().then((tinyscript) => ({ tinyscript }))
        : spec.id === 'quickjs-wasi'
          ? loadWASI().then((wasi) => ({ wasi }))
          : Promise.resolve({});
      made.set(spec.id, assets.then((loaded) => spec.make(loaded)));
    }
    return made.get(spec.id);
  };

  const picker = element('select', { class: 'bench__picker', 'aria-label': 'Workload' },
    ...workloads.map((workload) => element('option', { value: workload.id }, workload.name)));
  const extras = engines.filter((spec) => spec.extra);
  const extra = element('select', { class: 'bench__picker', 'aria-label': 'Also run in' },
    element('option', { value: '' }, 'No other engine'),
    ...extras.map((spec) => element('option', { value: spec.id }, `Also ${spec.name}`)));
  const editor = element('textarea', { class: 'bench__editor', spellcheck: 'false', 'aria-label': 'Program', rows: '18' });
  const runs = element('input', { class: 'bench__runs', type: 'number', min: '1', max: '20', value: '5', 'aria-label': 'Runs' });
  const run = element('button', { class: 'ta-btn ta-btn--primary', type: 'button' }, 'Run the engines');
  const reset = element('button', { class: 'ta-btn', type: 'button' }, 'Reset program');
  const results = element('tbody');
  const status = element('p', { class: 'bench__status', role: 'status' });
  const live = element('div', { class: 'bench__live' });
  const measured = element('div', { class: 'bench__counted' });

  const current = () => workloads.find((workload) => workload.id === picker.value);
  const edited = () => editor.value !== current().source;

  // What the report measured natively for this workload.
  function showMeasured() {
    const { times, name } = current();
    measured.replaceChildren();
    if (edited()) {
      measured.append(element('p', {}, 'Edited program: the native measurements are of the workloads as tinyscript ships them.'));
      return;
    }
    if (!times.tinyscript) {
      measured.append(element('p', {}, 'tinyscript has no time for this workload yet: its compiler refuses the program today. The report says why.'));
      return;
    }
    const names = ['tinyscript', 'QuickJS-ng', 'quickjs-wasi'];
    const values = [times.tinyscript, times['quickjs-ng'], times['quickjs-wasi']];
    if (values.some((value) => !value)) return;
    measured.append(
      element('p', { class: 'bench__counted-head' }, 'Measured natively for this workload by the benchmark report: median warm call, shorter is better.'),
      legend(names),
      bars(names, values, name));
  }

  function row(spec, outcome) {
    const cells = outcome.error
      ? [element('td', { colspan: '3' }, outcome.error)]
      : [element('td', {}, formatResult(outcome.result)), element('td', {}, `${milliseconds.format(median(outcome.times))} ms`), element('td', {}, String(outcome.times.length))];
    return element('tr', {}, element('th', { scope: 'row', title: spec.about }, spec.name), ...cells);
  }

  function choose() {
    editor.value = current().source;
    results.replaceChildren();
    live.replaceChildren();
    status.textContent = '';
    showMeasured();
  }

  picker.addEventListener('change', choose);
  reset.addEventListener('click', choose);
  editor.addEventListener('input', showMeasured);
  run.addEventListener('click', async () => {
    const source = editor.value;
    const times = Math.min(20, Math.max(1, Number(runs.value) || 5));
    const chosen = engines.filter((spec) => !spec.extra || spec.id === extra.value);
    run.disabled = true;
    results.replaceChildren();
    live.replaceChildren();
    const outcomes = [];
    for (const spec of chosen) {
      status.textContent = made.has(spec.id) ? `Running in ${spec.name}…` : `Loading and running ${spec.name}…`;
      await nextFrame();
      let outcome;
      try {
        outcome = await (await engine(spec)).run(source, { runs: times, deadline: DEADLINE });
      } catch (error) {
        outcome = { error: error.message };
      }
      outcomes.push({ spec, outcome });
      results.append(row(spec, outcome));
    }
    const done = outcomes.filter(({ outcome }) => !outcome.error);
    const agree = done.length > 0 && done.every(({ outcome }) => formatResult(outcome.result) === formatResult(done[0].outcome.result));
    if (done.length >= 2) {
      const names = done.map(({ spec }) => spec.name);
      const medians = done.map(({ outcome }) => median(outcome.times));
      const label = edited() ? 'Edited program' : current().name;
      live.append(
        element('p', { class: 'bench__counted-head' }, 'Measured right now in this browser: median warm call, shorter is better.'),
        legend(names),
        bars(names, medians, label));
    }
    if (done.length < outcomes.length) {
      status.textContent = 'An engine failed: its row says why.';
    } else if (!agree) {
      status.textContent = 'The engines returned different results.';
    } else {
      const ts = done.find(({ spec }) => spec.id === 'tinyscript');
      const wasi = done.find(({ spec }) => spec.id === 'quickjs-wasi');
      if (ts && wasi) {
        const ratio = median(wasi.outcome.times) / median(ts.outcome.times);
        status.textContent = `Every engine returned the same result. In WebAssembly here, tinyscript was ${(ratio >= 1 ? ratio : 1 / ratio).toFixed(1)}× ${ratio >= 1 ? 'faster' : 'slower'} than quickjs-wasi (medians).`;
      } else {
        status.textContent = 'Every engine returned the same result.';
      }
    }
    run.disabled = false;
  });

  root.append(element('div', { class: 'bench' },
    element('div', { class: 'bench__controls' }, picker, extra, element('label', { class: 'bench__runs-label' }, 'Runs ', runs), run, reset),
    editor,
    status,
    element('div', { class: 'table bench__results' }, element('div', { class: 'table__scroll' },
      element('table', {}, element('thead', {}, element('tr', {}, ...['Engine', 'Result', 'Median', 'Runs'].map((name) => element('th', { scope: 'col' }, name)))), results))),
    live,
    measured));
  choose();
}
