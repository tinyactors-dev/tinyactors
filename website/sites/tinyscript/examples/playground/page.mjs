// The playground on /playground/: pick one of tinyscript's benchmark
// workloads or edit it, run its main() in QuickJS (WebAssembly) and in the
// browser's own engine, and see what Callgrind counted for tinyscript and
// QuickJS on the same program. Its measuring code is bench.mjs and
// quickjs.mjs, which main.mjs runs in Node.js.

import { newQuickJSWASMModuleFromVariant } from 'quickjs-emscripten-core';
import variant from '@jitl/quickjs-singlefile-browser-release-sync';
import { median } from './bench.mjs';
import { inQuickJS } from './quickjs.mjs';

const DEADLINE = 5000;
const count = new Intl.NumberFormat('en-US');
const milliseconds = new Intl.NumberFormat('en-US', { maximumFractionDigits: 2, minimumFractionDigits: 2 });

function element(tag, attributes = {}, ...children) {
  const node = document.createElement(tag);
  for (const [name, value] of Object.entries(attributes)) node.setAttribute(name, value);
  node.append(...children);
  return node;
}

// The browser's engine in a worker, stopped at the deadline.
function inBrowser(source, runs) {
  return new Promise((resolve, reject) => {
    const worker = new Worker(new URL('./engine-worker.mjs', import.meta.url), { type: 'module' });
    const timer = setTimeout(() => { worker.terminate(); reject(new Error(`stopped after ${DEADLINE / 1000} s`)); }, DEADLINE * runs);
    worker.onmessage = ({ data }) => {
      clearTimeout(timer);
      worker.terminate();
      data.error ? reject(new Error(data.error)) : resolve(data);
    };
    worker.onerror = (event) => { clearTimeout(timer); worker.terminate(); reject(new Error(event.message)); };
    worker.postMessage({ source, runs });
  });
}

const nextFrame = () => new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve)));

export async function mount(root) {
  const { workloads, measured } = await (await fetch(new URL('./workloads.json', import.meta.url))).json();
  const QuickJS = newQuickJSWASMModuleFromVariant(variant);

  const picker = element('select', { class: 'bench__picker', 'aria-label': 'Workload' },
    ...workloads.map((workload) => element('option', { value: workload.id }, workload.name)));
  const editor = element('textarea', { class: 'bench__editor', spellcheck: 'false', 'aria-label': 'Program', rows: '18' });
  const runs = element('input', { class: 'bench__runs', type: 'number', min: '1', max: '20', value: '5', 'aria-label': 'Runs' });
  const run = element('button', { class: 'ta-btn ta-btn--primary', type: 'button' }, 'Run both engines');
  const reset = element('button', { class: 'ta-btn', type: 'button' }, 'Reset program');
  const results = element('tbody');
  const status = element('p', { class: 'bench__status', role: 'status' });
  const counted = element('div', { class: 'bench__counted' });

  const current = () => workloads.find((workload) => workload.id === picker.value);
  const edited = () => editor.value !== current().source;

  function showCounts() {
    const workload = current();
    counted.replaceChildren();
    if (edited()) {
      counted.append(element('p', {}, 'Edited program: Callgrind counts exist only for the workloads as tinyscript measured them.'));
      return;
    }
    const fewer = 1 - workload.tinyscript / workload.quickjs;
    counted.append(
      element('p', { class: 'bench__counted-head' }, `Instructions Callgrind counted for this workload, natively, at tinyscript commit ${measured}`),
      element('dl', {},
        element('div', {}, element('dt', {}, 'tinyscript'), element('dd', {}, count.format(workload.tinyscript))),
        element('div', {}, element('dt', {}, 'QuickJS'), element('dd', {}, count.format(workload.quickjs))),
        element('div', {}, element('dt', {}, 'Change'), element('dd', {}, `${(Math.abs(fewer) * 100).toFixed(1)}% ${fewer >= 0 ? 'fewer' : 'more'}`))));
  }

  function row(engine, outcome) {
    const cells = outcome.error
      ? [element('td', { colspan: '3' }, outcome.error)]
      : [element('td', {}, JSON.stringify(outcome.result)), element('td', {}, `${milliseconds.format(median(outcome.times))} ms`), element('td', {}, String(outcome.times.length))];
    return element('tr', {}, element('th', { scope: 'row' }, engine), ...cells);
  }

  function choose() {
    editor.value = current().source;
    results.replaceChildren();
    status.textContent = '';
    showCounts();
  }

  picker.addEventListener('change', choose);
  reset.addEventListener('click', choose);
  editor.addEventListener('input', showCounts);
  run.addEventListener('click', async () => {
    const source = editor.value;
    const times = Math.min(20, Math.max(1, Number(runs.value) || 5));
    run.disabled = true;
    results.replaceChildren();
    status.textContent = 'Running in QuickJS…';
    await nextFrame();
    let quickjs;
    try {
      quickjs = inQuickJS(await QuickJS, source, { runs: times, deadline: DEADLINE });
    } catch (error) {
      quickjs = { error: error.message };
    }
    results.append(row('QuickJS, compiled to WebAssembly', quickjs));
    status.textContent = 'Running in this browser’s engine…';
    let browser;
    try {
      browser = await inBrowser(source, times);
    } catch (error) {
      browser = { error: error.message };
    }
    results.append(row('This browser’s engine', browser));
    const agree = !quickjs.error && !browser.error && JSON.stringify(quickjs.result) === JSON.stringify(browser.result);
    status.textContent = quickjs.error || browser.error ? 'One engine failed: its row says why.'
      : agree ? `Both engines returned the same result. QuickJS took ${(median(quickjs.times) / median(browser.times)).toFixed(1)}× the time of this browser’s engine (medians).`
        : 'The engines returned different results.';
    run.disabled = false;
  });

  root.append(element('div', { class: 'bench' },
    element('div', { class: 'bench__controls' }, picker, element('label', { class: 'bench__runs-label' }, 'Runs ', runs), run, reset),
    editor,
    status,
    element('div', { class: 'table bench__results' }, element('div', { class: 'table__scroll' },
      element('table', {}, element('thead', {}, element('tr', {}, ...['Engine', 'Result', 'Median per run', 'Runs'].map((name) => element('th', { scope: 'col' }, name)))), results))),
    counted));
  choose();
}
