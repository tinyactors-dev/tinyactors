// The playground on /playground/: tap one of three curated workloads
// (Order book, Ant raytracer, Invoice index) or edit its code, then run
// all five engines (tinyscript, quickjs-ng, quickjs-wasi, djs, Psychoscript)
// for 20 runs each in this browser. Raytraced ant output is rendered live
// to a canvas beside the results.

import { engines } from './engines.mjs';
import { demos } from './demos.mjs';
import { median } from './bench.mjs';
import { decode as decodeWASM } from '../anatomy/image.mjs';

const DEFAULT_RUNS = 20;
const DEADLINE = 10000;
const CACHE_NAME = 'tinyscript-playground-wasm-v1';
const milliseconds = new Intl.NumberFormat('en-US', { maximumFractionDigits: 2, minimumFractionDigits: 2 });
const made = new Map();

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

function isImageResult(value) {
  return Boolean(
    value && typeof value === 'object'
    && value.kind === 'image'
    && Number.isInteger(value.width) && value.width > 0
    && Number.isInteger(value.height) && value.height > 0
    && typeof value.rgb === 'string',
  );
}

function resultKey(value) {
  if (value === undefined) return 'undefined';
  if (typeof value === 'bigint') return `${value}n`;
  if (isImageResult(value)) return `image:${value.width}x${value.height}:${value.checksum}:${value.rgb}`;
  return JSON.stringify(value);
}

function formatResult(value) {
  if (value === undefined) return 'undefined';
  if (typeof value === 'bigint') return `${value}n`;
  if (isImageResult(value)) {
    const hex = (Number(value.checksum) >>> 0).toString(16).padStart(8, '0');
    return `${value.width}×${value.height} · 0x${hex}`;
  }
  return JSON.stringify(value);
}

function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes <= 0) return '0 B';
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
  if (bytes >= 1024) return `${Math.round(bytes / 1024)} KiB`;
  return `${bytes} B`;
}

function decodeBase64(text) {
  const binary = atob(text);
  const out = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) out[i] = binary.charCodeAt(i);
  return out;
}

const BASELINE_RACE_MS = 1000;

function renderRaytracerRace(container, racers, { onStop } = {}) {
  const ordered = [...racers].sort((a, b) => a.medianMs - b.medianMs);
  const fastest = ordered[0];
  const fastestMs = Math.max(fastest.medianMs, 0.001);
  const firstKey = resultKey(fastest.image);
  const agreementCount = ordered.filter((r) => resultKey(r.image) === firstKey).length;
  const hex = (Number(fastest.image.checksum) >>> 0).toString(16).padStart(8, '0');
  const totalPixels = fastest.image.width * fastest.image.height;

  let rafID = 0;
  function stop() {
    if (rafID) {
      cancelAnimationFrame(rafID);
      rafID = 0;
    }
  }
  if (onStop) onStop(stop);

  const replayBtn = element('button', { class: 'ta-btn ta-btn--secondary bench__race-btn', type: 'button' }, 'Replay race');
  const finishBtn = element('button', { class: 'ta-btn bench__race-btn', type: 'button' }, 'Finish now');

  const tiles = ordered.map((racer, index) => {
    const ratio = racer.medianMs / fastestMs;
    const durationMs = BASELINE_RACE_MS * ratio;
    const width = racer.image.width;
    const height = racer.image.height;
    const rgb = decodeBase64(racer.image.rgb);
    const canvas = element('canvas', {
      class: 'bench__race-canvas',
      width: String(width),
      height: String(height),
      role: 'img',
      'aria-label': `Raytraced ant rendered by ${racer.name} (${width} by ${height} pixels, ${milliseconds.format(racer.medianMs)} ms)`,
    });
    const ctx = canvas.getContext('2d');
    const frame = ctx ? ctx.createImageData(width, height) : null;
    const badgeText = index === 0
      ? '1.0× fastest'
      : ratio < 1.005
        ? 'tied'
        : `${ratio < 1.1 ? ratio.toFixed(2) : ratio.toFixed(1)}× slower`;
    const badge = element('span', {
      class: index === 0 ? 'bench__race-badge bench__race-badge--lead' : 'bench__race-badge',
    }, badgeText);
    const progressFill = element('span', { class: index === 0 ? 'bench__race-fill bench__race-fill--lead' : 'bench__race-fill' });
    const meta = element('span', { class: 'bench__race-meta' }, `0 / ${totalPixels.toLocaleString('en-US')} px`);
    const card = element('article', {
      class: index === 0 ? 'bench__race-card bench__race-card--lead' : 'bench__race-card',
      'data-engine': racer.id,
      'data-state': 'painting',
    },
    element('header', { class: 'bench__race-card-head' },
      element('span', { class: 'bench__race-name' }, racer.name),
      badge),
    element('div', { class: 'bench__race-frame' }, canvas),
    element('span', { class: 'bench__race-track' }, progressFill),
    element('footer', { class: 'bench__race-card-foot' },
      meta,
      element('span', { class: 'bench__race-time' }, `${milliseconds.format(racer.medianMs)} ms`)));

    return { racer, index, ratio, durationMs, width, height, rgb, ctx, frame, card, progressFill, meta, painted: -1 };
  });

  function paintTile(tile, count) {
    const clamped = Math.max(0, Math.min(totalPixels, count));
    if (clamped === tile.painted) return;
    tile.painted = clamped;

    if (tile.ctx && tile.frame) {
      const dst = tile.frame.data;
      const rgb = tile.rgb;
      for (let i = 0; i < totalPixels; i++) {
        const d = i * 4;
        if (i < clamped) {
          const s = i * 3;
          dst[d] = rgb[s] ?? 0;
          dst[d + 1] = rgb[s + 1] ?? 0;
          dst[d + 2] = rgb[s + 2] ?? 0;
          dst[d + 3] = 255;
        } else if (i === clamped && clamped > 0 && clamped < totalPixels) {
          // Active scanline beam highlight at the leading pixel.
          dst[d] = 255;
          dst[d + 1] = 255;
          dst[d + 2] = 255;
          dst[d + 3] = 255;
        } else {
          // Subtle unrendered dark vellum backdrop so painted pixels pop clearly.
          dst[d] = 35;
          dst[d + 1] = 32;
          dst[d + 2] = 28;
          dst[d + 3] = 255;
        }
      }
      tile.ctx.putImageData(tile.frame, 0, 0);
    }

    const pct = (clamped / totalPixels) * 100;
    tile.progressFill.style.width = `${pct.toFixed(2)}%`;
    if (clamped >= totalPixels) {
      tile.card.dataset.state = 'done';
      const simSeconds = (tile.durationMs / 1000).toFixed(2);
      tile.meta.textContent = `Done · ${simSeconds} s`;
    } else {
      tile.card.dataset.state = 'painting';
      tile.meta.textContent = `${clamped.toLocaleString('en-US')} / ${totalPixels.toLocaleString('en-US')} px`;
    }
  }

  function finishAll() {
    stop();
    for (const tile of tiles) paintTile(tile, totalPixels);
    finishBtn.disabled = true;
  }

  function startRace() {
    stop();
    finishBtn.disabled = false;
    for (const tile of tiles) paintTile(tile, 0);
    const startTime = performance.now();

    function step(now) {
      const elapsed = now - startTime;
      let anyLeft = false;
      for (const tile of tiles) {
        const target = Math.floor(totalPixels * (elapsed / tile.durationMs));
        if (target < totalPixels) anyLeft = true;
        paintTile(tile, target);
      }
      if (anyLeft) {
        rafID = requestAnimationFrame(step);
      } else {
        rafID = 0;
        finishBtn.disabled = true;
      }
    }
    rafID = requestAnimationFrame(step);
  }

  replayBtn.addEventListener('click', startRace);
  finishBtn.addEventListener('click', finishAll);

  const summary = agreementCount > 1
    ? `${fastest.name} (${milliseconds.format(fastestMs)} ms) renders all ${totalPixels.toLocaleString('en-US')} pixels in 1.00 s; every other engine paints at its measured relative speed. Checksum 0x${hex}, bit-identical across ${agreementCount} engines.`
    : `${fastest.name} (${milliseconds.format(fastestMs)} ms) renders all ${totalPixels.toLocaleString('en-US')} pixels in 1.00 s. Checksum 0x${hex}.`;

  container.replaceChildren(
    element('section', { class: 'bench__race', 'aria-label': 'Raytracer pixel-by-pixel speed race' },
      element('header', { class: 'bench__race-head' },
        element('div', {},
          element('h3', { class: 'bench__race-title' }, 'Pixel-by-pixel speed race (64×64)'),
          element('p', { class: 'bench__race-sub' }, summary)),
        element('div', { class: 'bench__race-actions' }, replayBtn, finishBtn)),
      element('div', { class: 'bench__race-grid' }, ...tiles.map((t) => t.card))));

  const reduced = typeof matchMedia === 'function' && matchMedia('(prefers-reduced-motion: reduce)').matches;
  if (reduced) finishAll();
  else startRace();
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

// Loading skeleton shown synchronously while assets.json resolves.
function createSkeleton() {
  const bar = (extra = '') => element('span', { class: `bench__skeleton-block ${extra}`.trim() });
  return element('div', { class: 'bench__skeleton', 'aria-busy': 'true', 'aria-label': 'Loading playground' },
    element('div', { class: 'bench__skeleton-tiles' },
      bar('bench__skeleton-tile'),
      bar('bench__skeleton-tile'),
      bar('bench__skeleton-tile')),
    element('div', { class: 'bench__skeleton-controls' },
      bar('bench__skeleton-button bench__skeleton-button--wide'),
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
      bar('bench__skeleton-line bench__skeleton-line--w40')));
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

  const manifest = await fetch(new URL('./assets.json', import.meta.url))
    .then((response) => (response.ok ? response.json() : {}))
    .catch(() => ({}));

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

  let selectedID = demos[0].id;
  const current = () => demos.find((demo) => demo.id === selectedID) ?? demos[0];
  const edited = () => editor.value !== current().source;

  const tileButtons = new Map();
  const tiles = element('div', { class: 'bench__tiles', role: 'radiogroup', 'aria-label': 'Workload' },
    ...demos.map((demo) => {
      const button = element('button', {
        class: 'bench__tile',
        type: 'button',
        role: 'radio',
        'aria-checked': String(demo.id === selectedID),
        'data-demo': demo.id,
      },
      element('span', { class: 'bench__tile-kind' }, demo.kind),
      element('span', { class: 'bench__tile-name' }, demo.name),
      element('span', { class: 'bench__tile-summary' }, demo.summary));
      button.addEventListener('click', () => {
        if (run.disabled) return;
        selectedID = demo.id;
        choose();
      });
      tileButtons.set(demo.id, button);
      return button;
    }));

  const editor = element('textarea', { class: 'bench__editor', spellcheck: 'false', 'aria-label': 'Program', rows: '16' });
  const run = element('button', { class: 'ta-btn ta-btn--primary', type: 'button' });
  const inspectWASM = element('button', { class: 'ta-btn ta-btn--secondary', type: 'button' }, 'Inspect WebAssembly (--target wasm-host)');
  const reset = element('button', { class: 'ta-btn', type: 'button' }, 'Reset program');
  const note = element('span', { class: 'bench__note' });
  const results = element('tbody');
  const status = element('p', { class: 'bench__status', role: 'status' });
  const loaders = element('div', { class: 'bench__loaders', 'aria-live': 'polite' });
  const preview = element('div', { class: 'bench__preview' });
  const wasmView = element('div', { class: 'bench__wasm' });
  const live = element('div', { class: 'bench__live' });
  let downloadURL = null;
  let stopRace = null;

  function clearPreview() {
    if (stopRace) {
      stopRace();
      stopRace = null;
    }
    preview.replaceChildren();
  }

  function clearWASMView() {
    if (downloadURL) {
      URL.revokeObjectURL(downloadURL);
      downloadURL = null;
    }
    wasmView.replaceChildren();
  }

  function renderWASMView(bytes, ms) {
    clearWASMView();
    const valid = typeof WebAssembly !== 'undefined' && typeof WebAssembly.validate === 'function'
      ? WebAssembly.validate(bytes)
      : true;
    const decoded = decodeWASM(bytes);
    const sections = decoded.sections.map((section) => ({
      name: section.name,
      bytes: section.end - section.start,
      rows: section.rows || [],
    }));
    const codeSection = sections.find((s) => s.name === 'code');
    const importSection = sections.find((s) => s.name === 'import');
    const exportSection = sections.find((s) => s.name === 'export');
    const functionSection = sections.find((s) => s.name === 'function');

    const imports = (importSection?.rows ?? []).map((r) => String(r[1]));
    const exports = (exportSection?.rows ?? []).map((r) => `${r[0]} (${r[1]})`);
    const fileStem = edited() ? 'program' : current().id;
    downloadURL = URL.createObjectURL(new Blob([bytes], { type: 'application/wasm' }));

    const download = element('a', {
      class: 'ta-btn ta-btn--secondary bench__wasm-download',
      href: downloadURL,
      download: `${fileStem}.wasm`,
    }, `Download ${fileStem}.wasm (${formatBytes(bytes.length)})`);

    const stats = element('dl', { class: 'bench__wasm-stats' },
      ...[
        ['Module size', `${bytes.length.toLocaleString('en-US')} B (${formatBytes(bytes.length)})`],
        ['Code section', codeSection ? `${codeSection.bytes.toLocaleString('en-US')} B (${Math.round((codeSection.bytes / bytes.length) * 100)}%)` : '0 B'],
        ['Functions', String(functionSection?.rows?.length ?? 0)],
        ['Imports / Exports', `${imports.length} / ${exports.length}`],
      ].map(([k, v]) => element('div', { class: 'bench__wasm-stat' },
        element('dt', {}, k),
        element('dd', {}, v))));

    const ranked = [...sections].sort((a, b) => b.bytes - a.bytes);
    const shownSections = ranked.slice(0, 8);
    const otherSections = ranked.slice(8);
    if (otherSections.length) {
      shownSections.push({
        name: `${otherSections.length} other sections`,
        bytes: otherSections.reduce((sum, s) => sum + s.bytes, 0),
        rows: [],
      });
    }
    const maxBytes = Math.max(...shownSections.map((s) => s.bytes), 1);
    const sectionRows = element('ul', { class: 'bench__wasm-sections', role: 'list' },
      ...shownSections.map((section) => {
        const pct = Math.max((section.bytes / maxBytes) * 100, 1.5);
        const share = ((section.bytes / bytes.length) * 100).toFixed(1);
        const barClass = section.name === 'code'
          ? 'bench__wasm-bar bench__wasm-bar--code'
          : section.name.startsWith('tinyscript.')
            ? 'bench__wasm-bar bench__wasm-bar--meta'
            : 'bench__wasm-bar';
        return element('li', { class: 'bench__wasm-section' },
          element('span', { class: 'bench__wasm-section-name' }, section.name),
          element('span', { class: 'bench__wasm-section-track' },
            element('span', { class: barClass, style: `width: ${pct.toFixed(2)}%` })),
          element('span', { class: 'bench__wasm-section-size' }, `${section.bytes.toLocaleString('en-US')} B (${share}%)`));
      }));

    const chipList = (title, items, limit = 8) => {
      if (!items.length) return null;
      const shown = items.slice(0, limit);
      const extra = items.length - shown.length;
      return element('div', { class: 'bench__wasm-group' },
        element('h4', { class: 'bench__wasm-group-title' }, `${title} (${items.length})`),
        element('ul', { class: 'bench__wasm-chips', role: 'list' },
          ...shown.map((label) => element('li', { class: 'bench__wasm-chip' }, label)),
          ...(extra > 0 ? [element('li', { class: 'bench__wasm-chip bench__wasm-chip--more' }, `+${extra} more`)] : [])));
    };

    const groups = [chipList('Exports', exports, 8), chipList('Runtime imports', imports, 8)].filter(Boolean);
    const cliFull = `tinyscript compile --target wasm-host --link tinyscript-runtime.wasm ${fileStem}.ts --out ${fileStem}.wasm`;
    const cliCore = `tinyscript compile --target wasm-host --link tinyscript-runtime-core.wasm ${fileStem}.ts --out ${fileStem}.wasm`;

    wasmView.append(
      element('section', { class: 'bench__wasm-card', 'aria-label': 'Compiled WebAssembly inspection' },
        element('header', { class: 'bench__wasm-head' },
          element('div', {},
            element('h3', { class: 'bench__wasm-title' }, 'Compiled WebAssembly module'),
            element('p', { class: 'bench__wasm-sub' },
              `${valid ? 'Valid WebAssembly 1.0 binary' : 'WebAssembly binary'} · compiled in ${milliseconds.format(ms)} ms with `,
              element('code', {}, '--target wasm-host'))),
          download),
        stats,
        sectionRows,
        ...(groups.length ? [element('div', { class: 'bench__wasm-groups' }, ...groups)] : []),
        element('p', { class: 'bench__wasm-cli' },
          'Link as one standalone module — full runtime with ',
          element('code', {}, 'eval'),
          '/',
          element('code', {}, 'new Function'),
          ': ',
          element('code', {}, cliFull),
          ' · or half-size compiler-free runtime: ',
          element('code', {}, cliCore))));
  }

  const demoRuns = () => current().runs ?? DEFAULT_RUNS;
  const runLabel = (count) => `${count} ${count === 1 ? 'run' : 'runs'}`;

  function updateNote() {
    const count = demoRuns();
    run.textContent = `Run all ${engines.length} engines (${runLabel(count)})`;
    note.textContent = made.size === engines.length
      ? `All ${engines.length} engines loaded in memory · ${runLabel(count)} each`
      : `${engines.map((spec) => spec.name).join(' · ')} · ${runLabel(count)} each`;
  }

  function row(spec, outcome) {
    const cells = outcome.error
      ? [element('td', { colspan: '3', class: 'bench__error' }, outcome.error)]
      : [
        element('td', {}, formatResult(outcome.result)),
        element('td', {}, `${milliseconds.format(median(outcome.times))} ms`),
        element('td', {}, String(outcome.times.length)),
      ];
    return element('tr', {}, element('th', { scope: 'row', title: spec.about }, spec.name), ...cells);
  }

  function choose() {
    for (const [id, button] of tileButtons.entries()) {
      const active = id === selectedID;
      button.classList.toggle('bench__tile--active', active);
      button.setAttribute('aria-checked', String(active));
    }
    editor.value = current().source;
    results.replaceChildren();
    loaders.replaceChildren();
    clearPreview();
    clearWASMView();
    live.replaceChildren();
    status.textContent = '';
    updateNote();
  }

  reset.addEventListener('click', () => {
    if (!run.disabled && !inspectWASM.disabled) choose();
  });

  inspectWASM.addEventListener('click', async () => {
    const source = editor.value;
    run.disabled = true;
    inspectWASM.disabled = true;
    reset.disabled = true;
    for (const button of tileButtons.values()) button.disabled = true;
    clearWASMView();

    try {
      const tsSpec = engines.find((spec) => spec.id === 'tinyscript');
      if (!made.has('tinyscript')) {
        loaders.replaceChildren();
        const loaderRow = createLoaderRow(tsSpec, ASSETS.tinyscript, manifest.tinyscript?.bytes ?? 0);
        loaders.append(loaderRow.node);
        status.textContent = 'Loading tinyscript compiler…';
        await nextFrame();
        await loadEngine(tsSpec, loaderRow);
        updateNote();
      }
      status.textContent = 'Compiling ahead of time with --target wasm-host…';
      await nextFrame();
      const instance = await loadEngine(tsSpec);
      const { bytes, ms } = instance.compileWASMHost(source);
      renderWASMView(bytes, ms);
      status.textContent = `Compiled ${bytes.length.toLocaleString('en-US')} bytes of standard WebAssembly in ${milliseconds.format(ms)} ms.`;
    } catch (error) {
      status.textContent = error instanceof Error ? error.message : String(error);
    } finally {
      run.disabled = false;
      inspectWASM.disabled = false;
      reset.disabled = false;
      for (const button of tileButtons.values()) button.disabled = false;
    }
  });

  run.addEventListener('click', async () => {
    const source = editor.value;
    const runs = demoRuns();
    run.disabled = true;
    inspectWASM.disabled = true;
    for (const button of tileButtons.values()) button.disabled = true;
    reset.disabled = true;
    results.replaceChildren();
    clearPreview();
    live.replaceChildren();

    const loadErrors = new Map();
    const toLoad = engines.filter((spec) => !made.has(spec.id));
    loaders.replaceChildren();
    if (toLoad.length > 0) {
      const loaderRows = new Map();
      for (const spec of toLoad) {
        const asset = ASSETS[spec.id] ?? { label: 'engine', url: null, key: null };
        const loaderRow = createLoaderRow(spec, asset, manifest[spec.id]?.bytes ?? 0);
        loaderRows.set(spec.id, loaderRow);
        loaders.append(loaderRow.node);
      }
      status.textContent = `Loading ${toLoad.length} engines…`;
      await nextFrame();
      const settled = await Promise.allSettled(toLoad.map((spec) => loadEngine(spec, loaderRows.get(spec.id))));
      settled.forEach((entry, index) => {
        if (entry.status === 'rejected') loadErrors.set(toLoad[index].id, entry.reason);
      });
    }
    updateNote();

    const outcomes = [];
    const racers = [];

    for (const spec of engines) {
      status.textContent = `Running ${runs}× in ${spec.name}…`;
      await nextFrame();
      let outcome;
      if (loadErrors.has(spec.id)) {
        const error = loadErrors.get(spec.id);
        outcome = { error: error instanceof Error ? error.message : String(error) };
      } else {
        try {
          outcome = await (await loadEngine(spec)).run(source, { runs, deadline: DEADLINE });
        } catch (error) {
          outcome = { error: error.message };
        }
      }
      outcomes.push({ spec, outcome });
      results.append(row(spec, outcome));

      if (!outcome.error && isImageResult(outcome.result)) {
        racers.push({
          id: spec.id,
          name: spec.name,
          image: outcome.result,
          medianMs: median(outcome.times),
        });
      }
    }

    if (racers.length > 0) {
      renderRaytracerRace(preview, racers, {
        onStop(fn) {
          stopRace = fn;
        },
      });
    }

    const done = outcomes.filter(({ outcome }) => !outcome.error);
    const agree = done.length > 0 && done.every(({ outcome }) => resultKey(outcome.result) === resultKey(done[0].outcome.result));
    if (done.length >= 2) {
      const names = done.map(({ spec }) => spec.name);
      const medians = done.map(({ outcome }) => median(outcome.times));
      const label = edited() ? 'Edited program' : current().name;
      const metric = runs === 1 ? 'single run' : 'median warm call';
      live.append(
        element('p', { class: 'bench__counted-head' }, `Measured right now in this browser (${runLabel(runs)} each): ${metric}, shorter is better.`),
        legend(names),
        bars(names, medians, label));
    }

    if (done.length === 0) {
      status.textContent = 'Every engine failed: see each row for details.';
    } else if (!agree) {
      status.textContent = 'The engines returned different results.';
    } else if (done.length < outcomes.length) {
      const failed = outcomes.filter(({ outcome }) => outcome.error).map(({ spec }) => spec.name).join(', ');
      status.textContent = `${done.length} of ${outcomes.length} engines agreed on the result (${failed} could not run this program).`;
    } else {
      const ts = done.find(({ spec }) => spec.id === 'tinyscript');
      const wasi = done.find(({ spec }) => spec.id === 'quickjs-wasi');
      if (ts && wasi) {
        const ratio = median(wasi.outcome.times) / median(ts.outcome.times);
        status.textContent = `All ${done.length} engines returned the same result (${runLabel(runs)}). tinyscript was ${(ratio >= 1 ? ratio : 1 / ratio).toFixed(1)}× ${ratio >= 1 ? 'faster' : 'slower'} than quickjs-wasi.`;
      } else {
        status.textContent = `All ${done.length} engines returned the same result (${runLabel(runs)}).`;
      }
    }

    run.disabled = false;
    inspectWASM.disabled = false;
    for (const button of tileButtons.values()) button.disabled = false;
    reset.disabled = false;
  });

  const bench = element('div', { class: 'bench' },
    tiles,
    element('div', { class: 'bench__controls' }, run, inspectWASM, reset, note),
    editor,
    status,
    loaders,
    wasmView,
    preview,
    element('div', { class: 'table bench__results' }, element('div', { class: 'table__scroll' },
      element('table', {}, element('thead', {}, element('tr', {}, ...['Engine', 'Result', 'Median', 'Runs'].map((name) => element('th', { scope: 'col' }, name)))), results))),
    live);
  skeleton.replaceWith(bench);
  choose();
}
