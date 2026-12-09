// The playground on /playground/: pick a realistic workload (Order book,
// Ant raytracer, or Invoice index), run all five engines in place with zero
// layout shift, watch the Ant raytracer race pixel-by-pixel at relative speed
// (fastest = 1.00 s baseline), edit code, or inspect the compiled
// --target wasm WebAssembly binary.

import { engines } from './engines.mjs';
import { demos } from './demos.mjs';
import { median } from './bench.mjs';
import { decode as decodeWASM } from '../anatomy/image.mjs';

const DEFAULT_RUNS = 20;
const DEADLINE = 10000;
const BASELINE_RACE_MS = 1000;
const CACHE_NAME = 'tinyscript-playground-wasm-v1';
const milliseconds = new Intl.NumberFormat('en-US', { maximumFractionDigits: 2, minimumFractionDigits: 2 });
const made = new Map();

let highlighterPromise = null;
function loadHighlighter() {
  if (!highlighterPromise) {
    highlighterPromise = import('/assets/components/highlight.mjs').catch(() => null);
  }
  return highlighterPromise;
}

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

function formatRatio(ratio, isFastest) {
  if (isFastest) return '1.0× fastest';
  if (ratio < 1.005) return 'tied';
  return `${ratio < 1.1 ? ratio.toFixed(2) : ratio.toFixed(1)}× slower`;
}

function decodeBase64(text) {
  const binary = atob(text);
  const out = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) out[i] = binary.charCodeAt(i);
  return out;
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
      report({ phase: 'cached', loaded: buffer.byteLength, total: buffer.byteLength });
      return { buffer, cached: true, bytes: buffer.byteLength };
    }
    throw error;
  }

  if (response.status === 304 && cached) {
    const buffer = await cached.arrayBuffer();
    report({ phase: 'cached', loaded: buffer.byteLength, total: buffer.byteLength });
    return { buffer, cached: true, bytes: buffer.byteLength };
  }

  if (!response.ok) throw new Error(`${url}: HTTP ${response.status}`);

  const headerLength = Number(response.headers.get('content-length')) || 0;
  const compressed = Boolean(response.headers.get('content-encoding'));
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

// Pre-mounted 5-tile raytracer race grid: stays fixed in place while engines
// measure, then reorders fastest -> slowest and paints all 64x64 pixels live
// with the fastest engine as the 1.00 s baseline.
function createRaceController(engineSpecs) {
  let rafID = 0;
  let activeTiles = [];
  let totalPixels = 64 * 64;

  const title = element('h3', { class: 'bench__race-title' }, 'Pixel-by-pixel speed race (64×64)');
  const sub = element('p', { class: 'bench__race-sub' }, 'Click Run all 5 engines. The fastest engine renders all 4,096 pixels in 1.00 s; every other engine paints at its measured relative speed.');
  const replayBtn = element('button', { class: 'ta-btn ta-btn--secondary bench__race-btn', type: 'button', disabled: '' }, 'Replay race');
  const finishBtn = element('button', { class: 'ta-btn bench__race-btn', type: 'button', disabled: '' }, 'Finish now');
  const grid = element('div', { class: 'bench__race-grid' });
  const root = element('section', { class: 'bench__race', 'aria-label': 'Raytracer pixel-by-pixel speed race' },
    element('header', { class: 'bench__race-head' },
      element('div', {}, title, sub),
      element('div', { class: 'bench__race-actions' }, replayBtn, finishBtn)),
    grid);

  const slots = new Map();

  function stop() {
    if (rafID) {
      cancelAnimationFrame(rafID);
      rafID = 0;
    }
  }

  function clearCanvas(canvas, ctx, width, height) {
    if (!ctx) return;
    ctx.fillStyle = '#23201c';
    ctx.fillRect(0, 0, width, height);
  }

  function buildSlot(spec) {
    const canvas = element('canvas', {
      class: 'bench__race-canvas',
      width: '64',
      height: '64',
      role: 'img',
      'aria-label': `${spec.name} raytracer output`,
    });
    const ctx = canvas.getContext('2d');
    clearCanvas(canvas, ctx, 64, 64);
    const badge = element('span', { class: 'bench__race-badge' }, 'Ready');
    const fill = element('span', { class: 'bench__race-fill' });
    const meta = element('span', { class: 'bench__race-meta' }, '0 / 4,096 px');
    const time = element('span', { class: 'bench__race-time' }, '—');
    const card = element('article', {
      class: 'bench__race-card',
      'data-engine': spec.id,
      'data-state': 'idle',
    },
    element('header', { class: 'bench__race-card-head' },
      element('span', { class: 'bench__race-name' }, spec.name),
      badge),
    element('div', { class: 'bench__race-frame' }, canvas),
    element('span', { class: 'bench__race-track' }, fill),
    element('footer', { class: 'bench__race-card-foot' }, meta, time));
    return { spec, card, canvas, ctx, badge, fill, meta, time, frame: null, rgb: null, durationMs: BASELINE_RACE_MS, painted: -1 };
  }

  function resetIdle() {
    stop();
    activeTiles = [];
    slots.clear();
    grid.replaceChildren();
    for (const spec of engineSpecs) {
      const slot = buildSlot(spec);
      slots.set(spec.id, slot);
      grid.append(slot.card);
    }
    sub.textContent = 'Click Run all 5 engines. The fastest engine renders all 4,096 pixels in 1.00 s; every other engine paints at its measured relative speed.';
    replayBtn.disabled = true;
    finishBtn.disabled = true;
  }

  function setStatus(engineID, { badge, meta, time, state = 'working', pct = 0 }) {
    const slot = slots.get(engineID);
    if (!slot) return;
    slot.card.dataset.state = state;
    if (badge !== undefined) slot.badge.textContent = badge;
    if (meta !== undefined) slot.meta.textContent = meta;
    if (time !== undefined) slot.time.textContent = time;
    slot.fill.style.width = `${Math.max(0, Math.min(100, pct)).toFixed(1)}%`;
  }

  function paintTile(tile, count) {
    const clamped = Math.max(0, Math.min(totalPixels, count));
    if (clamped === tile.painted) return;
    tile.painted = clamped;

    if (tile.ctx && tile.frame && tile.rgb) {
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
          dst[d] = 255;
          dst[d + 1] = 255;
          dst[d + 2] = 255;
          dst[d + 3] = 255;
        } else {
          dst[d] = 35;
          dst[d + 1] = 32;
          dst[d + 2] = 28;
          dst[d + 3] = 255;
        }
      }
      tile.ctx.putImageData(tile.frame, 0, 0);
    }

    const pct = (clamped / totalPixels) * 100;
    tile.fill.style.width = `${pct.toFixed(2)}%`;
    if (clamped >= totalPixels) {
      tile.card.dataset.state = 'done';
      tile.meta.textContent = `Done · ${(tile.durationMs / 1000).toFixed(2)} s`;
    } else {
      tile.card.dataset.state = 'painting';
      tile.meta.textContent = `${clamped.toLocaleString('en-US')} / ${totalPixels.toLocaleString('en-US')} px`;
    }
  }

  function finishAll() {
    stop();
    for (const tile of activeTiles) paintTile(tile, totalPixels);
    finishBtn.disabled = true;
  }

  function startAnimation() {
    if (!activeTiles.length) return;
    stop();
    finishBtn.disabled = false;
    for (const tile of activeTiles) paintTile(tile, 0);
    const startTime = performance.now();

    function step(now) {
      const elapsed = now - startTime;
      let anyLeft = false;
      for (const tile of activeTiles) {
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

  function launch(racers) {
    stop();
    if (!racers.length) return;
    const ordered = [...racers].sort((a, b) => a.medianMs - b.medianMs);
    const fastest = ordered[0];
    const fastestMs = Math.max(fastest.medianMs, 0.001);
    const firstKey = resultKey(fastest.image);
    const agreement = ordered.filter((r) => resultKey(r.image) === firstKey).length;
    const hex = (Number(fastest.image.checksum) >>> 0).toString(16).padStart(8, '0');
    totalPixels = fastest.image.width * fastest.image.height;

    activeTiles = [];
    const fragment = document.createDocumentFragment();
    ordered.forEach((racer, index) => {
      const slot = slots.get(racer.id);
      if (!slot) return;
      const ratio = racer.medianMs / fastestMs;
      slot.durationMs = BASELINE_RACE_MS * ratio;
      slot.rgb = decodeBase64(racer.image.rgb);
      slot.canvas.width = racer.image.width;
      slot.canvas.height = racer.image.height;
      slot.frame = slot.ctx ? slot.ctx.createImageData(racer.image.width, racer.image.height) : null;
      slot.painted = -1;
      slot.card.classList.toggle('bench__race-card--lead', index === 0);
      slot.badge.classList.toggle('bench__race-badge--lead', index === 0);
      slot.fill.classList.toggle('bench__race-fill--lead', index === 0);
      slot.badge.textContent = formatRatio(ratio, index === 0);
      slot.time.textContent = `${milliseconds.format(racer.medianMs)} ms`;
      activeTiles.push(slot);
      fragment.append(slot.card);
    });
    for (const [id, slot] of slots.entries()) {
      if (!ordered.some((r) => r.id === id)) fragment.append(slot.card);
    }
    grid.replaceChildren(fragment);

    sub.textContent = agreement > 1
      ? `${fastest.name} (${milliseconds.format(fastestMs)} ms) renders all ${totalPixels.toLocaleString('en-US')} pixels in 1.00 s; every other engine paints at its measured relative speed. Checksum 0x${hex}, bit-identical across ${agreement} engines.`
      : `${fastest.name} (${milliseconds.format(fastestMs)} ms) renders all ${totalPixels.toLocaleString('en-US')} pixels in 1.00 s. Checksum 0x${hex}.`;

    replayBtn.disabled = false;
    const reduced = typeof matchMedia === 'function' && matchMedia('(prefers-reduced-motion: reduce)').matches;
    if (reduced) finishAll();
    else startAnimation();
  }

  replayBtn.addEventListener('click', startAnimation);
  finishBtn.addEventListener('click', finishAll);
  resetIdle();

  return { root, resetIdle, setStatus, launch, stop };
}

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
      bar('bench__skeleton-line bench__skeleton-line--w85'),
      bar('bench__skeleton-line bench__skeleton-line--w75'),
      bar('bench__skeleton-line bench__skeleton-line--w90'),
      bar('bench__skeleton-line bench__skeleton-line--w50')));
}

function buildWASMCard(bytes, ms, fileStem) {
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
  const downloadURL = URL.createObjectURL(new Blob([bytes], { type: 'application/wasm' }));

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
  const cliFull = `tinyscript build --target wasm ${fileStem}.ts`;
  const cliCore = `tinyscript build --target wasm --runtime core ${fileStem}.ts`;

  const node = element('section', { class: 'bench__wasm-card', 'aria-label': 'Compiled WebAssembly inspection' },
    element('header', { class: 'bench__wasm-head' },
      element('div', {},
        element('h3', { class: 'bench__wasm-title' }, 'Compiled WebAssembly module'),
        element('p', { class: 'bench__wasm-sub' },
          `${valid ? 'Valid WebAssembly 1.0 binary' : 'WebAssembly binary'} · compiled in ${milliseconds.format(ms)} ms with `,
          element('code', {}, '--target wasm'))),
      download),
    stats,
    sectionRows,
    ...(groups.length ? [element('div', { class: 'bench__wasm-groups' }, ...groups)] : []),
    element('p', { class: 'bench__wasm-cli' },
      'Build one standalone module (runs on Node.js, Wasmtime, or ',
      element('code', {}, `tinyscript ${fileStem}.wasm`),
      '): ',
      element('code', {}, cliFull),
      ' · or half-size compiler-free runtime: ',
      element('code', {}, cliCore)));

  return { node, downloadURL };
}

export async function mount(root) {
  const skeleton = createSkeleton();
  root.append(skeleton);

  const manifest = await fetch(new URL('./assets.json', import.meta.url))
    .then((response) => (response.ok ? response.json() : {}))
    .catch(() => ({}));

  function loadEngine(spec, onPhase) {
    if (made.has(spec.id)) {
      onPhase?.({ phase: 'ready', cached: true });
      return made.get(spec.id);
    }
    const asset = ASSETS[spec.id] ?? { label: 'engine', url: null, key: null };
    const expectedBytes = manifest[spec.id]?.bytes ?? 0;

    const promise = (async () => {
      try {
        const inputs = {};
        if (asset.url) {
          const result = await fetchWASM(asset.url(), {
            expectedBytes,
            onProgress: (state) => onPhase?.(state),
          });
          inputs[asset.key] = result.buffer;
          onPhase?.({ phase: 'compiling', bytes: result.bytes });
        } else {
          onPhase?.({ phase: 'compiling' });
        }
        const instance = await spec.make(inputs);
        onPhase?.({ phase: 'ready' });
        return instance;
      } catch (error) {
        made.delete(spec.id);
        onPhase?.({ phase: 'error', error });
        throw error;
      }
    })();

    made.set(spec.id, promise);
    return promise;
  }

  let selectedID = demos[0].id;
  let activeTab = 'results';
  let running = false;
  let runToken = 0;
  let wasmCacheSource = null;
  let downloadURL = null;

  const current = () => demos.find((demo) => demo.id === selectedID) ?? demos[0];
  const edited = () => editor.value !== current().source;
  const demoRuns = () => current().runs ?? DEFAULT_RUNS;
  const runLabel = (count) => `${count} ${count === 1 ? 'run' : 'runs'}`;

  // 1. Compact workload selector tiles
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
        if (running) cancelRun();
        selectedID = demo.id;
        chooseWorkload();
      });
      tileButtons.set(demo.id, button);
      return button;
    }));

  // 2. Unified action + view tab bar
  const runSpinner = element('span', { class: 'bench__spinner', 'aria-hidden': 'true' });
  const runText = element('span', {});
  const runBtn = element('button', { class: 'ta-btn ta-btn--primary bench__run-btn', type: 'button' }, runSpinner, runText);
  const stopBtn = element('button', { class: 'ta-btn bench__stop-btn', type: 'button', hidden: '' }, 'Stop');

  const editedDot = element('span', { class: 'bench__dot', hidden: '', 'aria-label': 'Modified' });
  const tabSpecs = [
    { id: 'results', label: 'Results' },
    { id: 'code', label: 'Code', extra: editedDot },
    { id: 'wasm', label: 'WebAssembly' },
  ];
  const tabButtons = new Map();
  const tabList = element('div', { class: 'bench__tabs', role: 'tablist', 'aria-label': 'Playground view' },
    ...tabSpecs.map((tab) => {
      const btn = element('button', {
        class: 'bench__tab',
        type: 'button',
        role: 'tab',
        id: `bench-tab-${tab.id}`,
        'aria-controls': `bench-panel-${tab.id}`,
        'aria-selected': String(tab.id === activeTab),
      }, tab.label, ...(tab.extra ? [tab.extra] : []));
      btn.addEventListener('click', () => switchTab(tab.id));
      tabButtons.set(tab.id, btn);
      return btn;
    }));

  const toolbar = element('div', { class: 'bench__bar' },
    element('div', { class: 'bench__bar-actions' }, runBtn, stopBtn),
    tabList);

  // 3a. Results panel (default active, always above the fold)
  const summary = element('p', { class: 'bench__summary', role: 'status' });
  const race = createRaceController(engines);
  const raceWrap = element('div', { class: 'bench__race-wrap', hidden: '' }, race.root);

  // Pre-allocated 5-row live scoreboard (zero pop-in layout shifts)
  const boardBody = element('div', { class: 'bench__board-rows' });
  const board = element('div', { class: 'bench__board', role: 'region', 'aria-label': 'Engine measurements' },
    element('div', { class: 'bench__board-head' },
      element('span', {}, 'Engine'),
      element('span', {}, 'Duration (shorter is faster)'),
      element('span', { class: 'bench__board-right' }, 'Time'),
      element('span', { class: 'bench__board-right' }, 'Result')),
    boardBody);

  const boardRows = new Map();
  function createBoardRow(spec) {
    const nameEl = element('span', { class: 'bench__row-name', title: spec.about }, spec.name);
    const barFill = element('span', { class: `bench__row-fill bench__row-fill--${spec.id}` });
    const barTrack = element('span', { class: 'bench__row-track' }, barFill);
    const ratioEl = element('span', { class: 'bench__row-ratio' }, 'Ready');
    const barCell = element('div', { class: 'bench__row-bar' }, barTrack, ratioEl);
    const timeEl = element('span', { class: 'bench__row-time' }, '—');
    const outEl = element('span', { class: 'bench__row-out' }, '—');
    const rowEl = element('div', { class: 'bench__row', 'data-engine': spec.id, 'data-state': 'idle' },
      nameEl, barCell, timeEl, outEl);
    return { spec, rowEl, barFill, ratioEl, timeEl, outEl };
  }

  function resetBoard() {
    boardBody.replaceChildren();
    boardRows.clear();
    for (const spec of engines) {
      const row = createBoardRow(spec);
      boardRows.set(spec.id, row);
      boardBody.append(row.rowEl);
    }
  }

  function updateBoardRow(id, { state, pct, ratio, time, out, lead = false, indeterminate = false }) {
    const row = boardRows.get(id);
    if (!row) return;
    row.rowEl.dataset.state = state;
    row.rowEl.classList.toggle('bench__row--lead', lead);
    row.barFill.classList.toggle('bench__row-fill--indeterminate', indeterminate);
    if (!indeterminate && pct !== undefined) row.barFill.style.width = `${Math.max(0, Math.min(100, pct)).toFixed(2)}%`;
    else if (indeterminate) row.barFill.style.width = '';
    if (ratio !== undefined) row.ratioEl.textContent = ratio;
    if (time !== undefined) row.timeEl.textContent = time;
    if (out !== undefined) {
      row.outEl.textContent = out;
      row.outEl.title = out;
    }
  }

  const resultsPanel = element('div', {
    class: 'bench__panel',
    id: 'bench-panel-results',
    role: 'tabpanel',
    'aria-labelledby': 'bench-tab-results',
  }, summary, raceWrap, board);

  // 3b. Code panel (live syntax-highlighted editable code using kit highlight.mjs)
  const codeFile = element('span', { class: 'bench__code-file' });
  const resetBtn = element('button', { class: 'ta-btn bench__reset-btn', type: 'button', disabled: '' }, 'Reset program');
  const highlightCode = element('code', { class: 'hljs' });
  const highlightPre = element('pre', { class: 'bench__highlight', 'aria-hidden': 'true' }, highlightCode);
  const editor = element('textarea', {
    class: 'bench__editor',
    spellcheck: 'false',
    autocomplete: 'off',
    autocorrect: 'off',
    autocapitalize: 'off',
    wrap: 'off',
    'aria-label': 'Program source',
    rows: '18',
  });
  const editorWrap = element('div', { class: 'bench__editor-wrap' }, highlightPre, editor);
  const codePanel = element('div', {
    class: 'bench__panel',
    id: 'bench-panel-code',
    role: 'tabpanel',
    'aria-labelledby': 'bench-tab-code',
    hidden: '',
  },
  element('div', { class: 'bench__code-head' },
    codeFile,
    element('span', { class: 'bench__code-hint' }, '⌘/Ctrl + Enter to run'),
    resetBtn),
  editorWrap);

  let highlighterMod = null;
  function syncHighlight() {
    const source = editor.value;
    const padded = source.endsWith('\n') ? `${source} ` : source;
    if (highlighterMod) {
      const { html } = highlighterMod.highlightText(padded, 'typescript', `${current().id}.ts`);
      highlightCode.innerHTML = html;
      editorWrap.classList.add('bench__editor-wrap--highlighted');
    } else {
      highlightCode.textContent = padded;
    }
    highlightPre.scrollTop = editor.scrollTop;
    highlightPre.scrollLeft = editor.scrollLeft;
  }
  loadHighlighter().then((mod) => {
    if (!mod) return;
    highlighterMod = mod;
    syncHighlight();
  });

  // 3c. WebAssembly inspection panel
  const wasmStatus = element('p', { class: 'bench__summary', role: 'status' });
  const wasmBody = element('div', { class: 'bench__wasm' });
  const wasmPanel = element('div', {
    class: 'bench__panel',
    id: 'bench-panel-wasm',
    role: 'tabpanel',
    'aria-labelledby': 'bench-tab-wasm',
    hidden: '',
  }, wasmStatus, wasmBody);

  const stage = element('div', { class: 'bench__stage' }, resultsPanel, codePanel, wasmPanel);

  function clearWASM() {
    if (downloadURL) {
      URL.revokeObjectURL(downloadURL);
      downloadURL = null;
    }
    wasmCacheSource = null;
    wasmBody.replaceChildren();
    wasmStatus.textContent = '';
  }

  function syncEditedState() {
    const isEdited = edited();
    editedDot.hidden = !isEdited;
    resetBtn.disabled = !isEdited;
    codeFile.textContent = isEdited ? `${current().id}.ts (edited)` : `${current().id}.ts`;
  }

  function syncRunButton(labelOverride = null) {
    runBtn.dataset.running = String(running);
    runBtn.disabled = running;
    stopBtn.hidden = !running;
    runText.textContent = labelOverride ?? `Run all ${engines.length} engines (${runLabel(demoRuns())})`;
  }

  function switchTab(id) {
    activeTab = id;
    for (const [tabID, btn] of tabButtons.entries()) {
      const selected = tabID === id;
      btn.setAttribute('aria-selected', String(selected));
      btn.classList.toggle('bench__tab--active', selected);
    }
    resultsPanel.hidden = id !== 'results';
    codePanel.hidden = id !== 'code';
    wasmPanel.hidden = id !== 'wasm';
    if (id === 'wasm') compileWASMView();
  }

  async function compileWASMView() {
    const source = editor.value;
    if (wasmCacheSource === source && wasmBody.childElementCount > 0) return;
    clearWASM();
    wasmStatus.textContent = made.has('tinyscript')
      ? 'Compiling ahead of time with --target wasm…'
      : 'Loading tinyscript compiler and compiling with --target wasm…';
    await nextFrame();
    try {
      const tsSpec = engines.find((spec) => spec.id === 'tinyscript');
      const instance = await loadEngine(tsSpec, (state) => {
        if (state.phase === 'downloading' && state.total > 0) {
          const pct = Math.min(100, Math.round((100 * state.loaded) / state.total));
          wasmStatus.textContent = `Loading tinyscript compiler (${pct}%)…`;
        }
      });
      if (editor.value !== source) return;
      const { bytes, ms } = instance.compileWASMHost(source);
      const fileStem = edited() ? 'program' : current().id;
      const built = buildWASMCard(bytes, ms, fileStem);
      downloadURL = built.downloadURL;
      wasmCacheSource = source;
      wasmBody.replaceChildren(built.node);
      wasmStatus.textContent = `Compiled ${bytes.length.toLocaleString('en-US')} bytes of standard WebAssembly in ${milliseconds.format(ms)} ms.`;
    } catch (error) {
      wasmStatus.textContent = error instanceof Error ? error.message : String(error);
    }
  }

  function cancelRun() {
    runToken += 1;
    running = false;
    race.stop();
    syncRunButton();
    summary.textContent = 'Run stopped.';
  }

  function chooseWorkload() {
    for (const [id, button] of tileButtons.entries()) {
      const active = id === selectedID;
      button.classList.toggle('bench__tile--active', active);
      button.setAttribute('aria-checked', String(active));
    }
    editor.value = current().source;
    syncHighlight();
    syncEditedState();
    clearWASM();
    resetBoard();
    const isRaytracer = current().id === 'raytracer';
    raceWrap.hidden = !isRaytracer;
    if (isRaytracer) race.resetIdle();
    else race.stop();
    summary.textContent = isRaytracer
      ? 'Ready to render the 64×64 raytraced ant across all 5 engines and race them pixel by pixel.'
      : `Ready to measure ${current().name} (${runLabel(demoRuns())} per engine) across all ${engines.length} engines.`;
    syncRunButton();
    if (activeTab === 'wasm') compileWASMView();
  }

  async function runBenchmark() {
    if (running) return;
    if (activeTab !== 'results') switchTab('results');
    const token = ++runToken;
    running = true;
    const source = editor.value;
    const runs = demoRuns();
    const isRaytracer = current().id === 'raytracer';

    resetBoard();
    raceWrap.hidden = !isRaytracer;
    if (isRaytracer) race.resetIdle();
    else race.stop();
    syncRunButton('Loading engines…');

    const loadErrors = new Map();
    const toLoad = engines.filter((spec) => !made.has(spec.id));
    if (toLoad.length > 0) {
      summary.textContent = `Loading ${toLoad.length} engine${toLoad.length === 1 ? '' : 's'}…`;
      for (const spec of toLoad) {
        updateBoardRow(spec.id, { state: 'loading', pct: 0, ratio: 'Queued…', time: '—', out: '—', indeterminate: true });
        if (isRaytracer) race.setStatus(spec.id, { badge: 'Loading…', meta: 'Downloading…', time: '—', state: 'working', pct: 15 });
      }
      await nextFrame();
      const settled = await Promise.allSettled(toLoad.map((spec) => loadEngine(spec, (state) => {
        if (token !== runToken) return;
        if (state.phase === 'downloading') {
          const pct = state.total > 0 ? Math.min(100, Math.round((100 * state.loaded) / state.total)) : 30;
          updateBoardRow(spec.id, { state: 'loading', pct, ratio: state.total > 0 ? `Downloading ${pct}%` : 'Downloading…', indeterminate: state.total <= 0 });
          if (isRaytracer) race.setStatus(spec.id, { badge: `${pct}%`, meta: 'Loading…', state: 'working', pct });
        } else if (state.phase === 'compiling') {
          updateBoardRow(spec.id, { state: 'loading', pct: 95, ratio: 'Initializing…' });
          if (isRaytracer) race.setStatus(spec.id, { badge: 'Init…', meta: 'Initializing…', state: 'working', pct: 90 });
        } else if (state.phase === 'ready') {
          updateBoardRow(spec.id, { state: 'ready', pct: 0, ratio: 'Loaded' });
          if (isRaytracer) race.setStatus(spec.id, { badge: 'Ready', meta: 'Waiting…', state: 'idle', pct: 0 });
        }
      })));
      if (token !== runToken) return;
      settled.forEach((entry, index) => {
        if (entry.status === 'rejected') loadErrors.set(toLoad[index].id, entry.reason);
      });
    }

    const outcomes = [];
    const racers = [];

    for (let i = 0; i < engines.length; i++) {
      if (token !== runToken) return;
      const spec = engines[i];
      syncRunButton(`Running ${spec.name} (${i + 1}/${engines.length})…`);
      summary.textContent = `Running ${spec.name} (${i + 1} of ${engines.length})…`;
      updateBoardRow(spec.id, { state: 'running', ratio: `Running ${runLabel(runs)}…`, time: '…', out: '…', indeterminate: true });
      if (isRaytracer) race.setStatus(spec.id, { badge: 'Measuring…', meta: 'Raytracing…', time: '…', state: 'working', pct: 50 });
      await nextFrame();
      if (token !== runToken) return;

      let outcome;
      if (loadErrors.has(spec.id)) {
        const error = loadErrors.get(spec.id);
        outcome = { error: error instanceof Error ? error.message : String(error) };
      } else {
        try {
          outcome = await (await loadEngine(spec)).run(source, { runs, deadline: DEADLINE });
        } catch (error) {
          outcome = { error: error instanceof Error ? error.message : String(error) };
        }
      }
      if (token !== runToken) return;

      outcomes.push({ spec, outcome });
      if (outcome.error) {
        updateBoardRow(spec.id, { state: 'error', pct: 0, ratio: 'Unsupported', time: '—', out: outcome.error });
        if (isRaytracer) race.setStatus(spec.id, { badge: 'Failed', meta: 'Unsupported', time: '—', state: 'error', pct: 0 });
      } else {
        const med = median(outcome.times);
        const formattedOut = formatResult(outcome.result);
        updateBoardRow(spec.id, { state: 'done', pct: 100, ratio: 'Measured', time: `${milliseconds.format(med)} ms`, out: formattedOut });
        if (isImageResult(outcome.result)) {
          racers.push({ id: spec.id, name: spec.name, image: outcome.result, medianMs: med });
          if (isRaytracer) race.setStatus(spec.id, { badge: 'Measured', meta: 'Waiting for race…', time: `${milliseconds.format(med)} ms`, state: 'idle', pct: 0 });
        }
      }
    }

    if (token !== runToken) return;

    // Sort scoreboard fastest -> slowest and render proportional speed bars
    const succeeded = outcomes
      .filter(({ outcome }) => !outcome.error)
      .map(({ spec, outcome }) => ({ spec, outcome, med: median(outcome.times) }))
      .sort((a, b) => a.med - b.med);
    const failed = outcomes.filter(({ outcome }) => outcome.error);

    if (succeeded.length > 0) {
      const fastestMs = Math.max(succeeded[0].med, 0.001);
      const slowestMs = Math.max(succeeded[succeeded.length - 1].med, 0.001);
      const fragment = document.createDocumentFragment();
      succeeded.forEach((entry, index) => {
        const ratio = entry.med / fastestMs;
        const pct = Math.max(2, (entry.med / slowestMs) * 100);
        updateBoardRow(entry.spec.id, {
          state: 'done',
          pct,
          ratio: formatRatio(ratio, index === 0),
          time: `${milliseconds.format(entry.med)} ms`,
          out: formatResult(entry.outcome.result),
          lead: index === 0,
        });
        fragment.append(boardRows.get(entry.spec.id).rowEl);
      });
      for (const { spec } of failed) fragment.append(boardRows.get(spec.id).rowEl);
      boardBody.replaceChildren(fragment);
    }

    if (racers.length > 0) {
      raceWrap.hidden = false;
      race.launch(racers);
    }

    const agree = succeeded.length > 0 && succeeded.every(({ outcome }) => resultKey(outcome.result) === resultKey(succeeded[0].outcome.result));
    if (succeeded.length === 0) {
      summary.textContent = 'Every engine failed — see each row for details.';
    } else if (!agree) {
      summary.textContent = 'The engines returned different results.';
    } else {
      const ts = succeeded.find(({ spec }) => spec.id === 'tinyscript');
      const wasi = succeeded.find(({ spec }) => spec.id === 'quickjs-wasi');
      const failedNames = failed.map(({ spec }) => spec.name).join(', ');
      const leadNote = ts && wasi
        ? ` tinyscript was ${(wasi.med / ts.med >= 1 ? wasi.med / ts.med : ts.med / wasi.med).toFixed(1)}× ${wasi.med >= ts.med ? 'faster' : 'slower'} than quickjs-wasi.`
        : '';
      summary.textContent = failed.length === 0
        ? `All ${succeeded.length} engines agreed (${runLabel(runs)} each).${leadNote}`
        : `${succeeded.length} of ${outcomes.length} engines agreed (${failedNames} could not run this program).${leadNote}`;
    }

    running = false;
    syncRunButton();
  }

  runBtn.addEventListener('click', runBenchmark);
  stopBtn.addEventListener('click', cancelRun);
  resetBtn.addEventListener('click', () => {
    editor.value = current().source;
    syncHighlight();
    syncEditedState();
    clearWASM();
  });
  editor.addEventListener('input', () => {
    syncHighlight();
    syncEditedState();
    wasmCacheSource = null;
  });
  editor.addEventListener('scroll', () => {
    highlightPre.scrollTop = editor.scrollTop;
    highlightPre.scrollLeft = editor.scrollLeft;
  });
  editor.addEventListener('keydown', (event) => {
    if ((event.metaKey || event.ctrlKey) && event.key === 'Enter') {
      event.preventDefault();
      runBenchmark();
    }
  });

  const bench = element('div', { class: 'bench' }, tiles, toolbar, stage);
  skeleton.replaceWith(bench);
  switchTab('results');
  chooseWorkload();
}
