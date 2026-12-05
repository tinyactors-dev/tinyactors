// The playground on /playground/: pick one of tinyscript's benchmark
// workloads or edit it, run its main() in tinyscript, quickjs-ng and
// quickjs-wasi (plus djs or Psychoscript if the reader adds one), and
// compare with what mise run bench:report measured natively on the same
// program. The engines are engines.mjs, which main.mjs runs in Node.js.

import { engines } from './engines.mjs';
import { median } from './bench.mjs';

const DEADLINE = 5000;
const CACHE_NAME = 'tinyscript-playground-wasm-v1';
const milliseconds = new Intl.NumberFormat('en-US', { maximumFractionDigits: 2, minimumFractionDigits: 2 });

const ASSETS = {
  tinyscript: {
    label: 'tinyscript.wasm',
    url: () => new URL('./tinyscript.wasm', import.meta.url).href,
    key: 'tinyscript',
  },
  'quickjs-ng': {
    label: 'emscripten-module.wasm',
    url: () => import.meta.resolve('@jitl/quickjs-ng-wasmfile-release-sync/wasm'),
    key: 'ngWASM',
  },
  'quickjs-wasi': {
    label: 'quickjs.wasm',
    url: () => import.meta.resolve('quickjs-wasi/quickjs.wasm'),
    key: 'wasi',
  },
  djs: {
    label: 'djs.wasm',
    url: () => import.meta.resolve('@earendil-works/djs/wasm/djs.wasm'),
    key: 'djsWASM',
  },
  psychoscript: {
    label: 'ES modules',
    url: null,
    key: null,
  },
};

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

function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes <= 0) return '0 B';
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
  if (bytes >= 1024) return `${Math.round(bytes / 1024)} KiB`;
  return `${bytes} B`;
}

const nextFrame = () => new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve)));

// Fetch a WebAssembly binary with streaming byte progress and ETag-backed
// Cache Storage revalidation (If-None-Match -> 304 Not Modified).
async function fetchWASM(url, { expectedBytes = 0, onProgress } = {}) {
  const report = (state) => { if (onProgress) onProgress(state); };
  const cache = typeof caches !== 'undefined' ? await caches.open(CACHE_NAME).catch(() => null) : null;
  const cached = cache ? await cache.match(url).catch(() => null) : null;
  const cachedEtag = cached?.headers.get('etag');

  const requestHeaders = {};
  if (cached && cachedEtag) {
    requestHeaders['If-None-Match'] = cachedEtag;
    report({ phase: 'checking', loaded: 0, total: expectedBytes });
  }

  let response;
  try {
    response = await fetch(url, cached && cachedEtag
      ? { headers: requestHeaders, cache: 'no-cache' }
      : { cache: 'default' });
  } catch (error) {
    if (cached) {
      const buffer = await cached.arrayBuffer();
      report({ phase: 'cached', loaded: buffer.byteLength, total: buffer.byteLength, status: 304 });
      return { buffer, cached: true, bytes: buffer.byteLength };
    }
    throw error;
  }

  if (response.status === 304 && cached) {
    const buffer = await cached.arrayBuffer();
    report({ phase: 'cached', loaded: buffer.byteLength, total: buffer.byteLength, status: 304 });
    return { buffer, cached: true, bytes: buffer.byteLength };
  }

  if (!response.ok) throw new Error(`${url}: HTTP ${response.status}`);

  const headerLength = Number(response.headers.get('content-length')) || 0;
  const compressed = Boolean(response.headers.get('content-encoding'));
  // Prefer the build manifest's exact uncompressed byte count so brotli/gzip
  // responses (which omit Content-Length on Cloudflare) still show 0-100%.
  const total = expectedBytes > 0 ? expectedBytes : (!compressed && headerLength > 0 ? headerLength : 0);

  let merged;
  if (response.body?.getReader) {
    const reader = response.body.getReader();
    const chunks = [];
    let loaded = 0;
    report({ phase: 'downloading', loaded: 0, total });
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      chunks.push(value);
      loaded += value.byteLength;
      report({ phase: 'downloading', loaded, total });
    }
    if (chunks.length === 1 && chunks[0].byteOffset === 0 && chunks[0].byteLength === chunks[0].buffer.byteLength) {
      merged = chunks[0];
    } else {
      merged = new Uint8Array(loaded);
      let offset = 0;
      for (const chunk of chunks) {
        merged.set(chunk, offset);
        offset += chunk.byteLength;
      }
    }
  } else {
    const buffer = await response.arrayBuffer();
    merged = new Uint8Array(buffer);
    report({ phase: 'downloading', loaded: merged.byteLength, total: merged.byteLength });
  }

  if (cache) {
    const etag = response.headers.get('etag');
    const storeHeaders = { 'content-type': 'application/wasm' };
    if (etag) storeHeaders.etag = etag;
    await cache.put(url, new Response(merged, { status: 200, headers: storeHeaders })).catch(() => {});
  }

  return { buffer: merged.buffer, cached: false, bytes: merged.byteLength };
}

// Loading skeleton shown synchronously while workloads.json and assets.json load.
function createSkeleton() {
  const bar = (extra = '') => element('span', { class: `bench__skeleton-block ${extra}`.trim() });
  return element('div', { class: 'bench__skeleton', 'aria-busy': 'true', 'aria-label': 'Loading playground' },
    element('div', { class: 'bench__skeleton-controls' },
      bar('bench__skeleton-picker'),
      bar('bench__skeleton-picker'),
      bar('bench__skeleton-runs'),
      bar('bench__skeleton-button'),
      bar('bench__skeleton-button')),
    element('div', { class: 'bench__skeleton-editor' },
      bar('bench__skeleton-line bench__skeleton-line--w60'),
      bar('bench__skeleton-line bench__skeleton-line--w85 bench__skeleton-line--indent'),
      bar('bench__skeleton-line bench__skeleton-line--w75 bench__skeleton-line--indent'),
      bar('bench__skeleton-line bench__skeleton-line--w90 bench__skeleton-line--indent2'),
      bar('bench__skeleton-line bench__skeleton-line--w50 bench__skeleton-line--indent2'),
      bar('bench__skeleton-line bench__skeleton-line--w70 bench__skeleton-line--indent'),
      bar('bench__skeleton-line bench__skeleton-line--w85 bench__skeleton-line--indent'),
      bar('bench__skeleton-line bench__skeleton-line--w60 bench__skeleton-line--indent'),
      bar('bench__skeleton-line bench__skeleton-line--w40')),
    element('div', { class: 'bench__skeleton-measured' },
      bar('bench__skeleton-line bench__skeleton-line--w60'),
      bar('bench__skeleton-track'),
      bar('bench__skeleton-track')));
}

// Per-engine download & initialization progress bar row.
function createLoaderRow(spec, asset, expectedBytes) {
  const meta = element('span', { class: 'bench__loader-meta' },
    expectedBytes ? `${formatBytes(expectedBytes)} · queued` : 'Queued');
  const fill = element('span', {
    class: `bench__loader-fill${spec.id === 'tinyscript' ? ' bench__loader-fill--tinyscript' : ''}`,
    style: 'width: 0%',
  });
  const track = element('div', {
    class: 'bench__loader-track',
    role: 'progressbar',
    'aria-label': `Loading ${spec.name}`,
    'aria-valuemin': '0',
    'aria-valuemax': '100',
    'aria-valuenow': '0',
  }, fill);
  const row = element('div', { class: 'bench__loader' },
    element('div', { class: 'bench__loader-head' },
      element('span', { class: 'bench__loader-title' },
        element('span', { class: 'bench__loader-name' }, spec.name),
        element('span', { class: 'bench__loader-asset' }, asset.label)),
      meta),
    track);

  let fromCache = false;
  let finalBytes = expectedBytes;

  function setIndeterminate(on) {
    fill.classList.toggle('bench__loader-fill--indeterminate', on);
    if (on) {
      track.removeAttribute('aria-valuenow');
      fill.style.width = '';
    }
  }

  return {
    node: row,
    update(state) {
      fill.classList.remove('bench__loader-fill--error');
      if (state.phase === 'checking') {
        setIndeterminate(true);
        meta.textContent = state.total ? `${formatBytes(state.total)} · checking ETag…` : 'Checking ETag…';
        return;
      }
      if (state.phase === 'downloading') {
        if (state.total > 0) {
          setIndeterminate(false);
          const pct = Math.min(100, Math.round((100 * state.loaded) / state.total));
          fill.style.width = `${pct}%`;
          track.setAttribute('aria-valuenow', String(pct));
          meta.textContent = `${formatBytes(state.loaded)} / ${formatBytes(state.total)} · ${pct}%`;
        } else {
          setIndeterminate(true);
          meta.textContent = `${formatBytes(state.loaded)} downloaded…`;
        }
        return;
      }
      if (state.phase === 'cached') {
        fromCache = true;
        finalBytes = state.loaded || finalBytes;
        setIndeterminate(false);
        fill.classList.add('bench__loader-fill--cached');
        fill.style.width = '100%';
        track.setAttribute('aria-valuenow', '100');
        meta.textContent = `${formatBytes(finalBytes)} · cached (304)`;
        return;
      }
      if (state.phase === 'compiling') {
        finalBytes = state.bytes || finalBytes;
        if (asset.url) {
          setIndeterminate(false);
          fill.style.width = '100%';
          track.setAttribute('aria-valuenow', '100');
          meta.textContent = fromCache
            ? `${formatBytes(finalBytes)} · cached (304) · compiling…`
            : `${formatBytes(finalBytes)} · compiling…`;
        } else {
          setIndeterminate(true);
          meta.textContent = 'Loading modules…';
        }
        return;
      }
      if (state.phase === 'ready') {
        setIndeterminate(false);
        fill.style.width = '100%';
        track.setAttribute('aria-valuenow', '100');
        if (fromCache) {
          fill.classList.add('bench__loader-fill--cached');
          meta.textContent = `${formatBytes(finalBytes)} · cached (304) · ready`;
        } else if (finalBytes > 0) {
          meta.textContent = `${formatBytes(finalBytes)} · ready`;
        } else {
          meta.textContent = 'Ready';
        }
        return;
      }
      if (state.phase === 'error') {
        setIndeterminate(false);
        fill.classList.add('bench__loader-fill--error');
        fill.style.width = '100%';
        track.setAttribute('aria-valuenow', '100');
        meta.textContent = 'Failed';
      }
    },
  };
}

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
  const skeleton = createSkeleton();
  root.append(skeleton);

  const [{ workloads }, manifest] = await Promise.all([
    fetch(new URL('./workloads.json', import.meta.url)).then((response) => {
      if (!response.ok) throw new Error(`workloads.json: HTTP ${response.status}`);
      return response.json();
    }),
    fetch(new URL('./assets.json', import.meta.url))
      .then((response) => (response.ok ? response.json() : {}))
      .catch(() => ({})),
  ]);

  const made = new Map();
  function loadEngine(spec, loaderRow) {
    if (made.has(spec.id)) return made.get(spec.id);
    const asset = ASSETS[spec.id] ?? { label: 'engine', url: null, key: null };
    const expectedBytes = manifest[spec.id]?.bytes ?? 0;

    const promise = (async () => {
      try {
        const inputs = {};
        if (asset.url) {
          const result = await fetchWASM(asset.url(), {
            expectedBytes,
            onProgress: (state) => loaderRow?.update(state),
          });
          inputs[asset.key] = result.buffer;
          loaderRow?.update({ phase: 'compiling', bytes: result.bytes });
        } else {
          loaderRow?.update({ phase: 'compiling' });
        }
        const instance = await spec.make(inputs);
        loaderRow?.update({ phase: 'ready' });
        return instance;
      } catch (error) {
        made.delete(spec.id);
        loaderRow?.update({ phase: 'error' });
        throw error;
      }
    })();

    made.set(spec.id, promise);
    return promise;
  }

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
  const loaders = element('div', { class: 'bench__loaders', 'aria-live': 'polite' });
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
    loaders.replaceChildren();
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

    const toLoad = chosen.filter((spec) => !made.has(spec.id));
    loaders.replaceChildren();
    if (toLoad.length > 0) {
      const loaderRows = new Map();
      for (const spec of toLoad) {
        const asset = ASSETS[spec.id] ?? { label: 'engine', url: null, key: null };
        const loaderRow = createLoaderRow(spec, asset, manifest[spec.id]?.bytes ?? 0);
        loaderRows.set(spec.id, loaderRow);
        loaders.append(loaderRow.node);
      }
      status.textContent = toLoad.length === 1
        ? `Loading ${toLoad[0].name}…`
        : `Loading ${toLoad.length} engines…`;
      await nextFrame();
      await Promise.allSettled(toLoad.map((spec) => loadEngine(spec, loaderRows.get(spec.id))));
    }

    const outcomes = [];
    for (const spec of chosen) {
      status.textContent = `Running in ${spec.name}…`;
      await nextFrame();
      let outcome;
      try {
        outcome = await (await loadEngine(spec)).run(source, { runs: times, deadline: DEADLINE });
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

  const bench = element('div', { class: 'bench' },
    element('div', { class: 'bench__controls' }, picker, extra, element('label', { class: 'bench__runs-label' }, 'Runs ', runs), run, reset),
    editor,
    status,
    loaders,
    element('div', { class: 'table bench__results' }, element('div', { class: 'table__scroll' },
      element('table', {}, element('thead', {}, element('tr', {}, ...['Engine', 'Result', 'Median', 'Runs'].map((name) => element('th', { scope: 'col' }, name)))), results))),
    live,
    measured);
  skeleton.replaceWith(bench);
  choose();
}
