// Interactive test262 Compatibility catalogue (/compatibility/).
// Loads tree.json on mount, lazily loads search.json, harness.json, and per-directory
// shards on demand, and runs every test in 4 dedicated Web Workers (tinyscript, djs,
// quickjs-wasi, Psychoscript) with hard worker-termination timeouts.

import '/assets/components/source.mjs';
import { RUNS_DEFAULT } from './harness-util.mjs';

const DATA_BASE = '/examples/compatibility/data';
const WORKER_URL = '/examples/compatibility/worker.mjs';
const DEFAULT_TEST_PATH = 'built-ins/Array/prototype/map/15.4.4.19-8-1.js';
const CURATED_TESTS = [
  { label: 'Temporal', path: 'built-ins/Temporal/PlainDate/prototype/add/argument-mixed-sign.js' },
  { label: 'Intl.NumberFormat', path: 'intl402/NumberFormat/prototype/format/engineering-scientific-de-DE.js' },
  { label: 'Iterator.map', path: 'built-ins/Iterator/prototype/map/argument-effect-order.js' },
  { label: 'Proxy traps', path: 'built-ins/Proxy/get/call-parameters.js' },
  { label: 'RegExp named groups', path: 'built-ins/RegExp/named-groups/duplicate-names-exec.js' },
  { label: 'Skipped: document.all', path: 'annexB/built-ins/Object/is/emulates-undefined.js' },
];
const FOLDER_LIST_INITIAL = 250;
const SINGLE_TEST_TIMEOUT_MS = 6000;
const BATCH_TEST_TIMEOUT_MS = 3000;
const ENGINE_IDS = ['tinyscript', 'djs', 'quickjs-wasi', 'psychoscript'];

const reducedMotion = () => window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches;

const el = (tag, attrs = {}, ...children) => {
  const node = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v === undefined || v === null || v === false) continue;
    if (k === 'class') node.className = v;
    else if (k === 'text') node.textContent = v;
    else if (k.startsWith('on') && typeof v === 'function') node.addEventListener(k.slice(2).toLowerCase(), v);
    else if (v === true) node.setAttribute(k, '');
    else node.setAttribute(k, String(v));
  }
  for (const child of children.flat()) {
    if (child === undefined || child === null || child === false) continue;
    node.append(typeof child === 'string' ? document.createTextNode(child) : child);
  }
  return node;
};

const fmtInt = (n) => Number(n || 0).toLocaleString('en-US');

const fmtMs = (ms) => {
  if (ms === null || ms === undefined || Number.isNaN(ms)) return '—';
  if (ms < 0.01) return '<0.01 ms';
  if (ms < 1) return `${ms.toFixed(2)} ms`;
  if (ms < 10) return `${ms.toFixed(2)} ms`;
  if (ms < 100) return `${ms.toFixed(1)} ms`;
  return `${Math.round(ms)} ms`;
};

// Manages one dedicated Web Worker per engine with hard timeout termination and clean respawn.
class EngineWorkerPool {
  constructor() {
    this.workers = new Map();
    this.reqCounter = 0;
  }

  getWorker(engineID) {
    let worker = this.workers.get(engineID);
    if (!worker) {
      worker = new Worker(`${WORKER_URL}?engine=${encodeURIComponent(engineID)}`, { type: 'module' });
      this.workers.set(engineID, worker);
    }
    return worker;
  }

  terminate(engineID) {
    const worker = this.workers.get(engineID);
    if (worker) {
      worker.terminate();
      this.workers.delete(engineID);
    }
  }

  terminateAll() {
    for (const id of [...this.workers.keys()]) this.terminate(id);
  }

  runTest(engineID, { test, fixtures, harness, runs = RUNS_DEFAULT, timeoutMs = SINGLE_TEST_TIMEOUT_MS, onProgress, signal }) {
    const reqID = ++this.reqCounter;
    return new Promise((resolve) => {
      let settled = false;
      const worker = this.getWorker(engineID);

      const finish = (result) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        worker.removeEventListener('message', onMessage);
        worker.removeEventListener('error', onError);
        if (signal) signal.removeEventListener('abort', onAbort);
        resolve(result);
      };

      const onAbort = () => {
        this.terminate(engineID);
        finish({ engine: engineID, verdict: 'cancelled', detail: 'cancelled', stats: { median: null, min: null, max: null, samples: [] } });
      };

      const onError = (err) => {
        this.terminate(engineID);
        finish({
          engine: engineID,
          verdict: 'fail',
          detail: err?.message || 'worker error',
          compileMs: null,
          separatesCompile: engineID !== 'djs',
          stats: { median: null, min: null, max: null, samples: [] },
          completed: 0,
          total: runs,
        });
      };

      const onMessage = (event) => {
        const data = event.data;
        if (!data || data.reqID !== reqID) return;
        if (data.type === 'progress') {
          if (onProgress) onProgress(data);
        } else if (data.type === 'done') {
          finish(data);
        }
      };

      const hardTimeoutMs = Math.max(timeoutMs * 2 + 4000, 12000);
      const timer = setTimeout(() => {
        this.terminate(engineID);
        finish({
          engine: engineID,
          verdict: 'timeout',
          detail: `worker terminated after ${Math.round(hardTimeoutMs / 1000)} s timeout`,
          compileMs: null,
          separatesCompile: engineID !== 'djs',
          stats: { median: null, min: null, max: null, samples: [] },
          completed: 0,
          total: runs,
        });
      }, hardTimeoutMs);

      worker.addEventListener('message', onMessage);
      worker.addEventListener('error', onError);
      if (signal) {
        if (signal.aborted) return onAbort();
        signal.addEventListener('abort', onAbort, { once: true });
      }
      worker.postMessage({ type: 'run-test', reqID, test, fixtures, harness, runs, timeoutMs });
    });
  }

  runOne(engineID, { test, fixtures, harness, timeoutMs = BATCH_TEST_TIMEOUT_MS, signal }) {
    const reqID = ++this.reqCounter;
    return new Promise((resolve) => {
      let settled = false;
      const worker = this.getWorker(engineID);

      const finish = (result) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        worker.removeEventListener('message', onMessage);
        worker.removeEventListener('error', onError);
        if (signal) signal.removeEventListener('abort', onAbort);
        resolve(result);
      };

      const onAbort = () => {
        this.terminate(engineID);
        finish({ engine: engineID, path: test.p, verdict: 'cancelled', detail: 'cancelled' });
      };

      const onError = (err) => {
        this.terminate(engineID);
        finish({ engine: engineID, path: test.p, verdict: 'fail', detail: err?.message || 'worker error' });
      };

      const onMessage = (event) => {
        const data = event.data;
        if (!data || data.reqID !== reqID) return;
        if (data.type === 'one-done') finish(data);
      };

      const hardTimeoutMs = Math.max(timeoutMs + 2500, 5000);
      const timer = setTimeout(() => {
        this.terminate(engineID);
        finish({ engine: engineID, path: test.p, verdict: 'timeout', detail: 'worker terminated after timeout' });
      }, hardTimeoutMs);

      worker.addEventListener('message', onMessage);
      worker.addEventListener('error', onError);
      if (signal) {
        if (signal.aborted) return onAbort();
        signal.addEventListener('abort', onAbort, { once: true });
      }
      worker.postMessage({ type: 'run-one', reqID, test, fixtures, harness, timeoutMs });
    });
  }
}

// Smooth numeric tween that respects prefers-reduced-motion: reduce.
function animateNumber(node, from, to, formatFn, durationMs = 240) {
  if (node._animFrame) cancelAnimationFrame(node._animFrame);
  if (reducedMotion() || from === null || from === undefined || to === null || to === undefined || Math.abs(to - from) < 0.001) {
    node._currentVal = to;
    node.textContent = formatFn(to);
    return;
  }
  const start = performance.now();
  const step = (now) => {
    const t = Math.min(1, (now - start) / durationMs);
    const eased = 1 - (1 - t) * (1 - t);
    const value = from + (to - from) * eased;
    node._currentVal = value;
    node.textContent = formatFn(value);
    if (t < 1) {
      node._animFrame = requestAnimationFrame(step);
    } else {
      node._animFrame = null;
      node._currentVal = to;
      node.textContent = formatFn(to);
    }
  };
  node._animFrame = requestAnimationFrame(step);
}

export async function mount(root) {
  root.classList.add('compat');
  root.replaceChildren(
    el('div', { class: 'compat__loading', role: 'status', 'aria-live': 'polite' },
      el('p', { text: 'Loading pinned test262 index…' })
    )
  );

  let treeData;
  try {
    const res = await fetch(`${DATA_BASE}/tree.json`);
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    treeData = await res.json();
  } catch (err) {
    root.replaceChildren(
      el('p', { class: 'compat__error', role: 'alert', text: `Could not load test262 index: ${err.message}` })
    );
    return;
  }

  const pool = new EngineWorkerPool();
  const shardCache = new Map();
  let searchDataPromise = null;
  let harnessPromise = null;

  const loadSearch = () => {
    if (!searchDataPromise) {
      searchDataPromise = fetch(`${DATA_BASE}/search.json`).then((r) => {
        if (!r.ok) throw new Error(`HTTP ${r.status} loading search index`);
        return r.json();
      });
    }
    return searchDataPromise;
  };

  const loadHarness = () => {
    if (!harnessPromise) {
      harnessPromise = fetch(`${DATA_BASE}/harness.json`).then((r) => {
        if (!r.ok) throw new Error(`HTTP ${r.status} loading harness`);
        return r.json();
      });
    }
    return harnessPromise;
  };

  const loadShard = async (shardID, { cache = true } = {}) => {
    if (shardCache.has(shardID)) return shardCache.get(shardID);
    const promise = fetch(`${DATA_BASE}/shards/${encodeURIComponent(shardID)}.json`).then((r) => {
      if (!r.ok) throw new Error(`HTTP ${r.status} loading shard ${shardID}`);
      return r.json();
    });
    if (cache) shardCache.set(shardID, promise);
    return promise;
  };

  // Map every tree node by path for quick lookup.
  const nodeByPath = new Map();
  const indexTree = (node) => {
    nodeByPath.set(node.p, node);
    if (node.ch) node.ch.forEach(indexTree);
  };
  indexTree(treeData.tree);

  // Collect all shard IDs under a tree node (used for folder listing & folder batch run).
  const collectShards = (node, out = new Set()) => {
    if (node.s) node.s.forEach((s) => out.add(s));
    if (node.ch) node.ch.forEach((child) => collectShards(child, out));
    return [...out];
  };

  const enginesMeta = Object.fromEntries(treeData.engines.map((e) => [e.id, e]));

  // State
  let selectedPath = null;
  let selectedTest = null;
  let selectedFixtures = null;
  let selectedFolderPath = 'built-ins/Array/prototype/map';
  let folderListLimit = FOLDER_LIST_INITIAL;
  let statusFilter = 'all'; // 'all' | 'pass' | 'fail' | 'skip'
  let featureFilter = '';
  let searchQuery = '';
  let searchLimit = 80;
  let activeRunAbort = null;
  let batchAbort = null;
  let mobileView = 'test'; // 'test' | 'browse' (used below 960px)

  const isMobileViewport = () => window.matchMedia && window.matchMedia('(max-width: 960px)').matches;

  // Per-engine card state for the active test
  const cardState = Object.fromEntries(
    ENGINE_IDS.map((id) => [
      id,
      { status: 'idle', verdict: null, detail: '', completed: 0, total: RUNS_DEFAULT, compileMs: null, separatesCompile: id !== 'djs', stats: { median: null, min: null, max: null, samples: [] } },
    ])
  );

  // ------------------------------------------------------------------ DOM
  const s = treeData.summary;

  // Top explorer toolbar: curated hard-feature quick picks + full-suite runner
  const pickButtons = CURATED_TESTS.map((item) =>
    el('button', {
      type: 'button',
      class: 'compat__pick',
      'data-pick-path': item.path,
      'aria-pressed': 'false',
      text: item.label,
      onClick: async () => {
        if (searchQuery || featureFilter || statusFilter !== 'all') {
          searchQuery = '';
          searchInput.value = '';
          featureFilter = '';
          featureSelect.value = '';
          statusFilter = 'all';
          for (const btn of statusButtons) {
            const active = btn.dataset.status === 'all';
            btn.classList.toggle('compat__pill--active', active);
            btn.setAttribute('aria-pressed', active ? 'true' : 'false');
          }
          renderBrowserList();
        }
        const dir = item.path.includes('/') ? item.path.slice(0, item.path.lastIndexOf('/')) : '';
        selectedPath = item.path;
        if (dir && nodeByPath.has(dir)) {
          await selectFolder(dir);
        }
        await selectTestByPath(item.path, null, { autoRun: true, scrollOnMobile: true });
      },
    }),
  );

  const runAllTestsBtn = el('button', {
    type: 'button',
    class: 'compat__run-all-btn',
    text: `Run all ${fmtInt(s.total)} tests`,
    title: `Streams ${fmtInt(collectShards(treeData.tree).length)} static shards across 4 Web Workers (cancellable anytime)`,
    onClick: () => {
      const allShards = collectShards(treeData.tree);
      runShardBatch('All test262', allShards, {
        pathPrefix: '',
        totalCount: s.total,
      });
    },
  });

  const toolbar = el('div', { class: 'compat__toolbar' },
    el('div', { class: 'compat__picks', role: 'group', 'aria-label': 'Curated test262 examples' },
      el('span', { class: 'compat__picks-label', text: 'Try:' }),
      ...pickButtons,
    ),
    runAllTestsBtn,
  );

  // Left pane: search, feature select, status filter, and ONE unified scrollable browser list
  const searchInput = el('input', {
    id: 'compat-search',
    type: 'search',
    class: 'compat__input',
    placeholder: 'Filter 52,338 tests by path…',
    'aria-label': 'Search test262 tests by path',
  });

  const featureSelect = el('select', {
    id: 'compat-feature',
    class: 'compat__select',
    'aria-label': 'Filter by ECMA-262 feature',
  },
    el('option', { value: '', text: `All features (${treeData.features.length})` }),
    ...treeData.features.map(([fname, count]) => el('option', { value: fname, text: `${fname} (${fmtInt(count)})` })),
  );

  const statusCounts = { all: s.total, pass: s.pass, fail: s.fail, skip: s.skip };
  const statusButtons = ['all', 'pass', 'fail', 'skip'].map((key) => {
    const label = key === 'all' ? 'All' : key === 'pass' ? 'Pass' : key === 'fail' ? `Fail (${fmtInt(statusCounts.fail)})` : 'Skip';
    return el('button', {
      type: 'button',
      class: `compat__pill${key === 'all' ? ' compat__pill--active' : ''}`,
      'aria-pressed': key === 'all' ? 'true' : 'false',
      'data-status': key,
      text: label,
      onClick: () => {
        statusFilter = key;
        searchLimit = 80;
        for (const btn of statusButtons) {
          const active = btn.dataset.status === key;
          btn.classList.toggle('compat__pill--active', active);
          btn.setAttribute('aria-pressed', active ? 'true' : 'false');
        }
        renderBrowserList();
      },
    });
  });

  const searchHead = el('div', { class: 'compat__pane-head', hidden: true });
  const searchResults = el('div', { class: 'compat__search-results', hidden: true });
  const drillContainer = el('div', { class: 'compat__drill' });

  const leftPane = el('aside', { class: 'compat__sidebar', 'aria-label': 'Browse test262 catalogue' },
    el('div', { class: 'compat__filters' },
      searchInput,
      featureSelect,
      el('div', { class: 'compat__pills', role: 'group', 'aria-label': 'Filter by Tinyscript status' }, ...statusButtons),
    ),
    searchHead,
    searchResults,
    drillContainer,
  );

  // Mobile view switcher (<= 960px only; hidden on desktop where both panes sit side by side).
  const tabTestBtn = el('button', {
    type: 'button',
    class: 'compat__tab compat__tab--active',
    'data-view': 'test',
    'aria-pressed': 'true',
    text: 'Test & results',
  });
  const tabBrowseBtn = el('button', {
    type: 'button',
    class: 'compat__tab',
    'data-view': 'browse',
    'aria-pressed': 'false',
    text: `Browse (${fmtInt(s.total)})`,
  });
  const mobileTabs = el('div', { class: 'compat__mobile-tabs', role: 'group', 'aria-label': 'Compatibility view' },
    tabTestBtn,
    tabBrowseBtn,
  );

  const setMobileView = (view, { scroll = false } = {}) => {
    mobileView = view;
    root.dataset.mobileView = view;
    tabTestBtn.classList.toggle('compat__tab--active', view === 'test');
    tabTestBtn.setAttribute('aria-pressed', view === 'test' ? 'true' : 'false');
    tabBrowseBtn.classList.toggle('compat__tab--active', view === 'browse');
    tabBrowseBtn.setAttribute('aria-pressed', view === 'browse' ? 'true' : 'false');
    if (scroll && isMobileViewport()) {
      const top = mobileTabs.getBoundingClientRect().top + window.scrollY - 68;
      if (Math.abs(window.scrollY - top) > 24) {
        window.scrollTo({ top: Math.max(0, top), behavior: reducedMotion() ? 'auto' : 'smooth' });
      }
    }
  };

  tabTestBtn.addEventListener('click', () => setMobileView('test'));
  tabBrowseBtn.addEventListener('click', () => setMobileView('browse'));

  // Right pane: batch panel (when active), test header + actions, 4 engine verdict cards, highlighted source
  const batchBox = el('div', { class: 'compat__batch', hidden: true });
  const testHeader = el('div', { class: 'compat__test-head' });
  const copyLinkBtn = el('button', {
    type: 'button',
    class: 'compat__action-btn',
    text: 'Copy link',
    onClick: async () => {
      if (!selectedPath) return;
      try {
        await navigator.clipboard.writeText(window.location.href);
        copyLinkBtn.textContent = 'Copied';
        setTimeout(() => { copyLinkBtn.textContent = 'Copy link'; }, 1600);
      } catch {
        copyLinkBtn.textContent = 'Link ready';
        setTimeout(() => { copyLinkBtn.textContent = 'Copy link'; }, 1600);
      }
    },
  });
  const runButton = el('button', { type: 'button', class: 'compat__run-btn', text: `Run again` });
  const stopButton = el('button', { type: 'button', class: 'compat__action-btn', text: 'Stop', hidden: true });
  const runStatus = el('p', { class: 'compat__run-status', role: 'status', 'aria-live': 'polite' });

  const controlsBar = el('div', { class: 'compat__controls' },
    runStatus,
    el('div', { class: 'compat__controls-actions' }, copyLinkBtn, runButton, stopButton),
  );

  // Engine verdict strip (4 equal compact cards; verdict first, honest compile vs run split second)
  const cardRefs = {};
  const cardsGrid = el('div', { class: 'compat__cards' },
    ...ENGINE_IDS.map((id) => {
      const meta = enginesMeta[id];
      const pill = el('span', { class: 'compat__verdict compat__verdict--idle', text: 'Ready' });
      const medianNode = el('strong', { class: 'compat__card-median', text: '—' });
      const metricKindNode = el('span', { class: 'compat__card-kind', text: id === 'djs' ? 'compile + run' : 'warm run' });
      const splitNode = el('span', { class: 'compat__card-split', text: '' });
      const barFill = el('span', { class: `compat__bar-fill compat__bar-fill--${id}`, style: 'width: 0%' });
      const barWrap = el('div', { class: 'compat__bar-track', role: 'presentation' }, barFill);
      const stripNode = el('div', { class: 'compat__strip', 'aria-label': `${meta.name} 10-run timing distribution` });
      const detailNode = el('p', { class: 'compat__card-detail', hidden: true });

      const card = el('article', { class: `compat__card compat__card--${id}`, 'data-engine': id },
        el('header', { class: 'compat__card-head' },
          el('div', { class: 'compat__card-title' },
            el('h3', { class: 'compat__card-name', text: meta.name }),
            el('span', { class: 'compat__card-ver', text: meta.version }),
          ),
          pill,
        ),
        el('div', { class: 'compat__card-metrics' },
          medianNode,
          metricKindNode,
        ),
        splitNode,
        barWrap,
        stripNode,
        detailNode,
      );

      cardRefs[id] = { card, pill, medianNode, metricKindNode, splitNode, barFill, stripNode, detailNode };
      return card;
    }),
  );

  const sourceViewer = el('ta-source', { lines: '', 'max-height': '30rem', label: 'Test source files' });
  const sourceSection = el('div', { class: 'compat__source' }, sourceViewer);

  const rightPane = el('div', { class: 'compat__main' },
    batchBox,
    testHeader,
    controlsBar,
    cardsGrid,
    sourceSection,
  );

  const layout = el('div', { class: 'compat__layout' }, leftPane, rightPane);
  root.dataset.mobileView = mobileView;
  root.replaceChildren(toolbar, mobileTabs, layout);

  // ------------------------------------------------------------------ Card rendering & animation
  function updateAllCards() {
    let maxMedian = 0;
    for (const id of ENGINE_IDS) {
      const st = cardState[id];
      if (st.stats.median !== null) maxMedian = Math.max(maxMedian, st.stats.median);
    }
    if (maxMedian <= 0) maxMedian = 1;

    for (const id of ENGINE_IDS) {
      const st = cardState[id];
      const ref = cardRefs[id];
      const v = st.verdict;

      let pillClass = 'compat__verdict';
      let pillText = 'Ready';
      if (st.status === 'running') {
        pillClass += ' compat__verdict--running';
        pillText = st.completed > 0 ? `${st.completed}/${st.total}` : 'Running…';
      } else if (v === 'pass') {
        pillClass += ' compat__verdict--pass';
        pillText = 'Pass';
      } else if (v === 'fail') {
        pillClass += ' compat__verdict--fail';
        pillText = 'Fail';
      } else if (v === 'refused') {
        pillClass += ' compat__verdict--refused';
        pillText = 'Refused';
      } else if (v === 'timeout') {
        pillClass += ' compat__verdict--timeout';
        pillText = 'Timeout';
      } else {
        pillClass += ' compat__verdict--idle';
      }
      ref.pill.className = pillClass;
      ref.pill.textContent = pillText;
      ref.card.dataset.verdict = v || st.status;

      // Primary timing readout
      if (st.stats.median !== null) {
        animateNumber(ref.medianNode, ref.medianNode._currentVal ?? 0, st.stats.median, fmtMs);
      } else {
        ref.medianNode._currentVal = null;
        ref.medianNode.textContent = '—';
      }

      // Honest compile vs run disclosure right under the primary metric
      if (st.separatesCompile && st.compileMs !== null && st.compileMs !== undefined && (v === 'pass' || v === 'fail')) {
        ref.splitNode.textContent = `compile ${fmtMs(st.compileMs)} (once)`;
      } else if (!st.separatesCompile && st.stats.median !== null) {
        ref.splitNode.textContent = 'compile + run combined';
      } else if (st.status === 'running') {
        ref.splitNode.textContent = 'measuring 10 runs…';
      } else {
        ref.splitNode.textContent = '';
      }

      // Comparative median bar (with log-friendly floor so fast engines stay legible)
      if (st.stats.median !== null) {
        const pct = Math.max(4, Math.min(100, (st.stats.median / maxMedian) * 100));
        ref.barFill.hidden = false;
        ref.barFill.style.width = `${pct.toFixed(1)}%`;
      } else {
        ref.barFill.hidden = true;
        ref.barFill.style.width = '0%';
      }

      // Self-scaled 10-run jitter strip (scaled to each engine's own min..max so fast engines show real spread)
      if (st.stats.samples.length > 0) {
        const lo = st.stats.min ?? 0;
        const hi = st.stats.max ?? lo;
        const span = hi - lo;
        const track = el('div', { class: 'compat__strip-track' });
        for (const sample of st.stats.samples) {
          const left = span > 0.0001
            ? 4 + ((sample - lo) / span) * 92
            : 50;
          track.append(el('span', { class: 'compat__strip-dot', style: `left: ${left.toFixed(1)}%`, title: fmtMs(sample) }));
        }
        if (st.stats.median !== null) {
          const medLeft = span > 0.0001
            ? 4 + ((st.stats.median - lo) / span) * 92
            : 50;
          track.append(el('span', { class: 'compat__strip-med', style: `left: ${medLeft.toFixed(1)}%`, title: `median ${fmtMs(st.stats.median)}` }));
        }
        ref.stripNode.replaceChildren(
          track,
          el('div', { class: 'compat__strip-axis' },
            el('span', { text: fmtMs(lo) }),
            el('span', { text: `${st.stats.samples.length} runs` }),
            el('span', { text: fmtMs(hi) }),
          ),
        );
      } else {
        ref.stripNode.replaceChildren();
      }

      // Error / refusal / expected-negative detail
      if (st.detail) {
        ref.detailNode.hidden = false;
        ref.detailNode.textContent = st.detail;
      } else {
        ref.detailNode.hidden = true;
        ref.detailNode.textContent = '';
      }
    }
  }

  // ------------------------------------------------------------------ Run single test in 4 workers
  async function runActiveTest() {
    if (!selectedTest) return;
    if (batchAbort) {
      batchAbort.abort();
      batchAbort = null;
    }
    if (activeRunAbort) {
      activeRunAbort.abort();
      activeRunAbort = null;
    }
    const controller = new AbortController();
    activeRunAbort = controller;

    runButton.disabled = true;
    stopButton.hidden = false;
    runStatus.textContent = `Loading test262 harness and running ${RUNS_DEFAULT} iterations per engine…`;

    for (const id of ENGINE_IDS) {
      cardState[id] = {
        status: 'running',
        verdict: null,
        detail: '',
        completed: 0,
        total: RUNS_DEFAULT,
        compileMs: null,
        separatesCompile: id !== 'djs',
        stats: { median: null, min: null, max: null, samples: [] },
      };
    }
    updateAllCards();

    let harness;
    try {
      harness = await loadHarness();
    } catch (err) {
      runStatus.textContent = `Could not load harness: ${err.message}`;
      runButton.disabled = false;
      stopButton.hidden = true;
      return;
    }
    if (controller.signal.aborted) return;

    const test = selectedTest;
    const fixtures = selectedFixtures;

    await Promise.all(
      ENGINE_IDS.map((id) =>
        pool.runTest(id, {
          test,
          fixtures,
          harness,
          runs: RUNS_DEFAULT,
          timeoutMs: SINGLE_TEST_TIMEOUT_MS,
          signal: controller.signal,
          onProgress: (prog) => {
            if (controller.signal.aborted) return;
            cardState[id] = {
              status: 'running',
              verdict: prog.verdict,
              detail: prog.detail || '',
              completed: prog.completed,
              total: prog.total,
              compileMs: prog.compileMs,
              separatesCompile: prog.separatesCompile,
              stats: prog.stats,
            };
            updateAllCards();
          },
        }).then((res) => {
          if (controller.signal.aborted) return;
          cardState[id] = {
            status: 'done',
            verdict: res.verdict,
            detail: res.detail || '',
            completed: res.completed || 0,
            total: res.total || RUNS_DEFAULT,
            compileMs: res.compileMs,
            separatesCompile: res.separatesCompile,
            stats: res.stats || { median: null, min: null, max: null, samples: [] },
          };
          updateAllCards();
        }),
      ),
    );

    if (!controller.signal.aborted) {
      activeRunAbort = null;
      runButton.disabled = false;
      stopButton.hidden = true;
      const summary = ENGINE_IDS.map((id) => `${enginesMeta[id].name}: ${cardState[id].verdict || '—'}`).join(' · ');
      runStatus.textContent = `Completed (${RUNS_DEFAULT} runs each) — ${summary}`;
    }
  }

  runButton.addEventListener('click', () => runActiveTest());
  stopButton.addEventListener('click', () => {
    if (activeRunAbort) {
      activeRunAbort.abort();
      activeRunAbort = null;
    }
    runButton.disabled = false;
    stopButton.hidden = true;
    runStatus.textContent = 'Run stopped.';
  });

  // ------------------------------------------------------------------ Select a test
  async function selectTestByPath(path, shardIDHint, { autoRun = true, scrollOnMobile = false } = {}) {
    if (scrollOnMobile && isMobileViewport()) {
      setMobileView('test', { scroll: true });
    }
    if (autoRun) {
      runStatus.textContent = 'Loading test…';
    }
    let shardID = shardIDHint;
    if (!shardID) {
      const search = await loadSearch();
      const idx = search.paths.indexOf(path);
      if (idx === -1) return;
      shardID = search.shards[search.s[idx]];
    }
    const shard = await loadShard(shardID);
    const entry = shard.tests.find((t) => t.p === path);
    if (!entry) return;

    selectedPath = path;
    selectedTest = entry;
    const dir = path.includes('/') ? path.slice(0, path.lastIndexOf('/')) : '';
    selectedFixtures = (shard.fixtures && shard.fixtures[dir]) || null;

    // Update URL hash for deep linking without scrolling
    const hash = `#test=${encodeURIComponent(path)}`;
    if (window.location.hash !== hash) {
      history.replaceState(null, '', hash);
    }

    // Highlight active quick-pick chip and active sidebar row (both drill and search lists)
    for (const btn of pickButtons) {
      const active = btn.dataset.pickPath === path;
      btn.classList.toggle('compat__pick--active', active);
      btn.setAttribute('aria-pressed', active ? 'true' : 'false');
    }
    for (const btn of root.querySelectorAll('.compat__test-item, .compat__drill-row--test')) {
      const active = btn.dataset.path === path;
      btn.classList.toggle('compat__test-item--active', active && btn.classList.contains('compat__test-item'));
      btn.classList.toggle('compat__drill-row--active', active && btn.classList.contains('compat__drill-row--test'));
      btn.setAttribute('aria-current', active ? 'true' : 'false');
    }

    // Render metadata header
    const badges = [];
    const expLabel = entry.ex === 'pass' ? 'Tinyscript expected: pass'
      : entry.ex === 'fail' ? 'Tinyscript expected: fail'
        : `Tinyscript skipped: ${entry.sk?.c || 'skip'}`;
    badges.push(el('span', { class: `compat__badge compat__badge--${entry.ex}`, text: expLabel }));
    if (entry.n) {
      badges.push(el('span', { class: 'compat__badge compat__badge--neg', text: `negative: ${entry.n.phase} ${entry.n.type}` }));
    }
    for (const fl of entry.fl || []) {
      badges.push(el('span', { class: 'compat__badge compat__badge--flag', text: `flag:${fl}` }));
    }
    for (const feat of entry.f || []) {
      badges.push(el('span', { class: 'compat__badge compat__badge--feat', text: feat }));
    }
    for (const inc of entry.i || []) {
      badges.push(el('span', { class: 'compat__badge compat__badge--inc', text: `include:${inc}` }));
    }

    const skipNotice = entry.sk
      ? el('p', { class: 'compat__skip-note' },
        el('strong', { text: `${entry.sk.c}: ` }),
        entry.sk.d || '',
        entry.sk.p ? [' (', el('code', { text: entry.sk.p }), ')'] : '',
      )
      : null;

    const slashAt = entry.p.lastIndexOf('/');
    const folderPart = slashAt === -1 ? '' : entry.p.slice(0, slashAt + 1);
    const filePart = slashAt === -1 ? entry.p : entry.p.slice(slashAt + 1);

    testHeader.replaceChildren(
      ...[
        el('div', { class: 'compat__path-row' },
          folderPart ? el('span', { class: 'compat__test-dir', text: folderPart }) : null,
          el('code', { class: 'compat__test-path', text: filePart, title: entry.p }),
        ),
        entry.d ? el('p', { class: 'compat__test-desc', text: entry.d }) : null,
        el('div', { class: 'compat__badges' }, ...badges),
        skipNotice,
      ].filter(Boolean),
    );

    const sourceFiles = [
      { name: filePart, language: 'javascript', code: entry.src || '', note: 'pinned test262' },
    ];
    if (selectedFixtures) {
      for (const [fixtureName, fixtureText] of Object.entries(selectedFixtures).sort(([a], [b]) => a.localeCompare(b))) {
        sourceFiles.push({ name: fixtureName, code: fixtureText, note: 'fixture' });
      }
    }
    sourceViewer.setFiles(sourceFiles, { lines: true, active: 0 });

    if (autoRun && !batchAbort) {
      runActiveTest();
    } else if (!batchAbort) {
      for (const id of ENGINE_IDS) {
        cardState[id] = { status: 'idle', verdict: null, detail: '', completed: 0, total: RUNS_DEFAULT, compileMs: null, separatesCompile: id !== 'djs', stats: { median: null, min: null, max: null, samples: [] } };
      }
      updateAllCards();
      runStatus.textContent = 'Select Run to execute this test in all 4 engines.';
    }
  }

  // ------------------------------------------------------------------ Streaming folder / filter / full-suite batch runner
  async function runShardBatch(label, shardIDs, { pathPrefix = '', allowedPaths = null, totalCount = 0 } = {}) {
    if (activeRunAbort) {
      activeRunAbort.abort();
      activeRunAbort = null;
      runButton.disabled = false;
      stopButton.hidden = true;
    }
    if (batchAbort) {
      batchAbort.abort();
      batchAbort = null;
    }
    const controller = new AbortController();
    batchAbort = controller;

    const total = totalCount;
    const startedAt = performance.now();
    let currentTestPath = '';
    let shardsDone = 0;
    const tally = Object.fromEntries(
      ENGINE_IDS.map((id) => [id, { done: 0, pass: 0, fail: 0, refused: 0, timeout: 0 }]),
    );

    const stopBatchBtn = el('button', {
      type: 'button',
      class: 'ta-btn ta-btn--secondary compat__batch-stop',
      text: 'Stop run',
      onClick: () => {
        controller.abort();
        batchAbort = null;
      },
    });
    const closeBatchBtn = el('button', {
      type: 'button',
      class: 'ta-btn ta-btn--secondary compat__batch-dismiss',
      text: 'Dismiss',
      hidden: true,
      onClick: () => { batchBox.hidden = true; },
    });
    const batchStatus = el('p', {
      class: 'compat__batch-status',
      role: 'status',
      'aria-live': 'polite',
      text: `Starting ${label}…`,
    });
    const batchStats = el('p', { class: 'compat__batch-meta', text: `Shard 0/${shardIDs.length}` });
    const batchPath = el('p', { class: 'compat__batch-path', text: '\u00a0' });
    const batchRows = el('div', { class: 'compat__batch-rows' });

    let rafID = 0;
    const drawBatch = () => {
      rafID = 0;
      const elapsedSec = Math.max(0.001, (performance.now() - startedAt) / 1000);
      const minDone = Math.min(...ENGINE_IDS.map((id) => tally[id].done));
      const maxDone = Math.max(...ENGINE_IDS.map((id) => tally[id].done));
      const ratePerSec = (maxDone / elapsedSec).toFixed(1);
      batchStats.textContent = `Shard ${shardsDone}/${shardIDs.length} · ${ratePerSec} tests/s`;
      batchPath.textContent = currentTestPath || '\u00a0';
      batchPath.title = currentTestPath || '';

      batchRows.replaceChildren(
        ...ENGINE_IDS.map((id) => {
          const t = tally[id];
          const denom = total > 0 ? total : Math.max(1, t.done);
          const passPct = (t.pass / denom) * 100;
          const failPct = (t.fail / denom) * 100;
          const refPct = ((t.refused + t.timeout) / denom) * 100;
          const rate = t.done > 0 ? `${Math.round((t.pass / t.done) * 100)}% pass` : '0% pass';
          return el('div', { class: 'compat__batch-row' },
            el('div', { class: 'compat__batch-head' },
              el('strong', { text: enginesMeta[id].name }),
              el('span', { class: 'compat__batch-rate', text: rate }),
            ),
            el('div', { class: 'compat__batch-nums', text: `${fmtInt(t.done)}/${fmtInt(total)} · ${fmtInt(t.pass)} pass · ${fmtInt(t.fail)} fail · ${fmtInt(t.refused)} ref${t.timeout ? ` · ${fmtInt(t.timeout)} to` : ''}` }),
            el('div', { class: 'compat__batch-track' },
              el('span', { class: 'compat__batch-seg compat__batch-seg--pass', style: `width: ${passPct.toFixed(2)}%` }),
              el('span', { class: 'compat__batch-seg compat__batch-seg--fail', style: `width: ${failPct.toFixed(2)}%` }),
              el('span', { class: 'compat__batch-seg compat__batch-seg--refused', style: `width: ${refPct.toFixed(2)}%` }),
            ),
          );
        }),
      );
      if (!controller.signal.aborted && minDone < total) {
        batchStatus.textContent = `${fmtInt(maxDone)} / ${fmtInt(total)} tests landed`;
      }
    };

    const scheduleRender = () => {
      if (rafID) return;
      rafID = requestAnimationFrame(drawBatch);
    };

    batchBox.hidden = false;
    if (isMobileViewport()) setMobileView('test', { scroll: true });
    batchBox.replaceChildren(
      el('div', { class: 'compat__batch-top' },
        el('div', { class: 'compat__batch-info' },
          el('h3', { class: 'compat__batch-title', text: label }),
          batchStatus,
          batchStats,
        ),
        el('div', { class: 'compat__batch-actions' }, stopBatchBtn, closeBatchBtn),
      ),
      batchPath,
      batchRows,
    );
    drawBatch();

    const harness = await loadHarness();
    if (controller.signal.aborted) {
      batchStatus.textContent = `Stopped ${label}.`;
      stopBatchBtn.hidden = true;
      closeBatchBtn.hidden = false;
      return;
    }

    // Stream one shard at a time so even running all 52,338 tests keeps browser memory flat.
    const cacheShards = shardIDs.length <= 6;
    for (const sid of shardIDs) {
      if (controller.signal.aborted) break;
      shardsDone += 1;
      let data;
      try {
        data = await loadShard(sid, { cache: cacheShards });
      } catch {
        continue;
      }
      if (controller.signal.aborted) break;

      const items = [];
      for (const entry of data.tests) {
        if (pathPrefix && !entry.p.startsWith(pathPrefix)) continue;
        if (allowedPaths && !allowedPaths.has(entry.p)) continue;
        const dir = entry.p.includes('/') ? entry.p.slice(0, entry.p.lastIndexOf('/')) : '';
        items.push({ entry, fixtures: (data.fixtures && data.fixtures[dir]) || null });
      }
      if (items.length === 0) continue;

      await Promise.all(
        ENGINE_IDS.map(async (id) => {
          for (const item of items) {
            if (controller.signal.aborted) break;
            currentTestPath = item.entry.p;
            const res = await pool.runOne(id, {
              test: item.entry,
              fixtures: item.fixtures,
              harness,
              timeoutMs: BATCH_TEST_TIMEOUT_MS,
              signal: controller.signal,
            });
            if (controller.signal.aborted) break;
            const t = tally[id];
            t.done += 1;
            if (res.verdict === 'pass') t.pass += 1;
            else if (res.verdict === 'refused') t.refused += 1;
            else if (res.verdict === 'timeout') t.timeout += 1;
            else t.fail += 1;
            scheduleRender();
          }
        }),
      );
    }

    if (rafID) {
      cancelAnimationFrame(rafID);
      rafID = 0;
    }
    drawBatch();
    stopBatchBtn.hidden = true;
    closeBatchBtn.hidden = false;
    if (controller.signal.aborted) {
      batchStatus.textContent = `Stopped ${label}.`;
    } else {
      batchAbort = null;
      batchStatus.textContent = `Finished ${label}.`;
    }
  }

  // ------------------------------------------------------------------ Unified folder & breadcrumb browser
  function scrollActiveIntoContainer(container) {
    if (!container) return;
    const active = container.querySelector('.compat__drill-row--active, .compat__test-item--active');
    if (!active) return;
    const cRect = container.getBoundingClientRect();
    const aRect = active.getBoundingClientRect();
    const targetTop = container.scrollTop + (aRect.top - cRect.top) - (container.clientHeight - aRect.height) / 2;
    container.scrollTop = Math.max(0, targetTop);
  }

  let lastFolderData = { node: treeData.tree, items: [] };

  async function selectFolder(folderPath) {
    selectedFolderPath = folderPath;
    folderListLimit = FOLDER_LIST_INITIAL;
    const node = folderPath === '' ? treeData.tree : nodeByPath.get(folderPath);
    if (!node) return;

    if (folderPath === '') {
      lastFolderData = { node: treeData.tree, items: [] };
      renderDrill(treeData.tree, []);
      return;
    }

    const shardIDs = collectShards(node);
    const maxPreviewShards = 6;
    const shardsToLoad = shardIDs.slice(0, maxPreviewShards);
    const loaded = await Promise.all(shardsToLoad.map((sid) => loadShard(sid).then((data) => ({ sid, data }))));
    const prefix = `${folderPath}/`;
    const folderItems = [];
    for (const { sid, data } of loaded) {
      for (const entry of data.tests) {
        if (entry.p.startsWith(prefix)) {
          const dir = entry.p.slice(0, entry.p.lastIndexOf('/'));
          folderItems.push({ sid, entry, fixtures: (data.fixtures && data.fixtures[dir]) || null });
        }
      }
    }
    lastFolderData = { node, items: folderItems };
    renderDrill(node, folderItems);
  }

  // Single unified breadcrumb + scrollable folder/test list used on both desktop and mobile.
  function renderDrill(node, folderItems) {
    const crumbs = [
      el('button', {
        type: 'button',
        class: `compat__crumb${node.p === '' ? ' compat__crumb--current' : ''}`,
        text: 'All',
        onClick: () => selectFolder(''),
      }),
    ];
    if (node.p) {
      const parts = node.p.split('/');
      let acc = '';
      for (const part of parts) {
        acc = acc ? `${acc}/${part}` : part;
        const target = acc;
        crumbs.push(el('span', { class: 'compat__crumb-sep', 'aria-hidden': 'true', text: '›' }));
        crumbs.push(el('button', {
          type: 'button',
          class: `compat__crumb${target === node.p ? ' compat__crumb--current' : ''}`,
          text: part,
          onClick: () => selectFolder(target),
        }));
      }
    }

    const children = node.ch || [];
    const directPrefix = node.p ? `${node.p}/` : '';
    const directTests = children.length > 0
      ? folderItems.filter(({ entry }) => !entry.p.slice(directPrefix.length).includes('/'))
      : folderItems;

    // Guarantee any active deep-linked test is always rendered inside the list slice.
    const selectedIdx = selectedPath ? directTests.findIndex(({ entry }) => entry.p === selectedPath) : -1;
    const effectiveLimit = Math.max(folderListLimit, selectedIdx >= 0 ? selectedIdx + 24 : 0);

    const runBtn = node.c[0] > 0 && node.p
      ? el('button', {
        type: 'button',
        class: 'compat__drill-run',
        text: `Run folder (${fmtInt(node.c[0])})`,
        onClick: () => {
          const allNodeShards = collectShards(node);
          runShardBatch(
            `Folder run: ${node.p}`,
            allNodeShards,
            { pathPrefix: `${node.p}/`, totalCount: node.c[0] },
          );
        },
      })
      : null;

    const listItems = [];
    for (const child of children) {
      listItems.push(
        el('li', {},
          el('button', {
            type: 'button',
            class: 'compat__drill-row compat__drill-row--dir',
            onClick: () => selectFolder(child.p),
          },
            el('span', { class: 'compat__drill-name', text: child.n }),
            el('span', { class: 'compat__drill-meta', text: `${fmtInt(child.c[1])}/${fmtInt(child.c[0])} ›` }),
          ),
        ),
      );
    }
    for (const { sid, entry } of directTests.slice(0, effectiveLimit)) {
      const isActive = entry.p === selectedPath;
      listItems.push(
        el('li', {},
          el('button', {
            type: 'button',
            class: `compat__drill-row compat__drill-row--test${isActive ? ' compat__drill-row--active' : ''}`,
            'data-path': entry.p,
            'aria-current': isActive ? 'true' : 'false',
            onClick: () => selectTestByPath(entry.p, sid, { autoRun: true, scrollOnMobile: true }),
          },
            el('span', { class: `compat__dot compat__dot--${entry.ex}`, 'aria-hidden': 'true' }),
            el('span', { class: 'compat__drill-name', text: entry.p.slice(directPrefix.length) }),
            el('span', { class: 'compat__drill-meta', text: entry.ex }),
          ),
        ),
      );
    }

    const listEl = el('ul', { class: 'compat__drill-list', role: 'list' }, ...listItems);
    const moreBtn = directTests.length > effectiveLimit
      ? el('button', {
        type: 'button',
        class: 'compat__more-btn',
        text: `Show all ${fmtInt(directTests.length)} tests in folder`,
        onClick: () => {
          folderListLimit = directTests.length;
          renderDrill(node, folderItems);
        },
      })
      : null;

    drillContainer.replaceChildren(
      ...[
        el('nav', { class: 'compat__crumbs', 'aria-label': 'Folder path' }, ...crumbs),
        el('div', { class: 'compat__drill-bar' },
          el('span', { class: 'compat__drill-summary', text: `${fmtInt(node.c[1])} pass · ${fmtInt(node.c[2])} fail · ${fmtInt(node.c[3])} skip` }),
          runBtn,
        ),
        listEl,
        moreBtn,
      ].filter(Boolean),
    );

    requestAnimationFrame(() => scrollActiveIntoContainer(listEl));
  }

  // ------------------------------------------------------------------ Search / filter mode vs Folder drill mode
  const STATUS_MAP = { pass: 0, fail: 1, skip: 2 };
  const STATUS_NAMES = ['pass', 'fail', 'skip'];

  async function renderBrowserList() {
    const isFiltering = searchQuery.trim() !== '' || featureFilter !== '' || statusFilter !== 'all';
    root.dataset.filtering = isFiltering ? 'true' : 'false';
    if (!isFiltering) {
      searchHead.hidden = true;
      searchResults.hidden = true;
      drillContainer.hidden = false;
      return;
    }

    drillContainer.hidden = true;
    searchHead.hidden = false;
    searchResults.hidden = false;
    searchHead.replaceChildren(
      el('div', { class: 'compat__pane-head-row' },
        el('span', { class: 'compat__pane-title', text: 'Matching tests' }),
        el('span', { class: 'compat__pane-meta', text: 'Searching…' }),
      ),
    );

    const search = await loadSearch();
    const tokens = searchQuery.trim().toLowerCase().split(/\s+/).filter(Boolean);
    const wantStatus = statusFilter === 'all' ? -1 : STATUS_MAP[statusFilter];
    const wantFeature = featureFilter ? search.features.indexOf(featureFilter) : -1;

    const matches = [];
    const totalPaths = search.paths.length;
    for (let i = 0; i < totalPaths; i++) {
      if (wantStatus !== -1 && search.st[i] !== wantStatus) continue;
      if (wantFeature !== -1 && !search.f[i].includes(wantFeature)) continue;
      if (tokens.length > 0) {
        const lower = search.paths[i].toLowerCase();
        let ok = true;
        for (const tok of tokens) {
          if (!lower.includes(tok)) { ok = false; break; }
        }
        if (!ok) continue;
      }
      matches.push(i);
    }

    const runMatchingBtn = matches.length > 0
      ? el('button', {
        type: 'button',
        class: 'compat__match-run',
        text: matches.length === 1 ? 'Run matching test' : `Run all ${fmtInt(matches.length)} matching`,
        title: `Run all ${fmtInt(matches.length)} matching tests across 4 Web Workers (cancellable anytime)`,
        onClick: () => {
          const shardSet = new Set();
          const allowedPaths = new Set();
          for (const idx of matches) {
            shardSet.add(search.shards[search.s[idx]]);
            allowedPaths.add(search.paths[idx]);
          }
          const parts = [];
          if (featureFilter) parts.push(featureFilter);
          if (searchQuery.trim()) parts.push(`"${searchQuery.trim()}"`);
          if (statusFilter !== 'all') parts.push(statusFilter);
          const filterLabel = parts.length > 0 ? parts.join(' · ') : 'filtered';
          runShardBatch(
            `Matching: ${filterLabel} (${fmtInt(matches.length)})`,
            [...shardSet],
            { allowedPaths, totalCount: matches.length },
          );
        },
      })
      : null;

    searchHead.replaceChildren(
      el('div', { class: 'compat__pane-head-row' },
        el('span', { class: 'compat__pane-title', text: 'Matching tests' }),
        el('span', { class: 'compat__pane-meta', text: `${fmtInt(matches.length)} of ${fmtInt(totalPaths)}` }),
      ),
      runMatchingBtn,
    );

    if (matches.length === 0) {
      const emptyMsg = statusFilter === 'fail' && !searchQuery.trim() && !featureFilter
        ? '0 expected failures on this commit. All in-scope tests pass.'
        : 'No tests match those filters.';
      searchResults.replaceChildren(el('p', { class: 'compat__empty', text: emptyMsg }));
      return;
    }

    const slice = matches.slice(0, searchLimit);
    const listEl = el('ul', { class: 'compat__test-list compat__test-list--search', role: 'list' },
      ...slice.map((idx) => {
        const p = search.paths[idx];
        const sid = search.shards[search.s[idx]];
        const st = STATUS_NAMES[search.st[idx]];
        return el('li', {},
          el('button', {
            type: 'button',
            class: `compat__test-item${p === selectedPath ? ' compat__test-item--active' : ''}`,
            'data-path': p,
            'aria-current': p === selectedPath ? 'true' : 'false',
            onClick: () => selectTestByPath(p, sid, { autoRun: true, scrollOnMobile: true }),
          },
            el('span', { class: `compat__dot compat__dot--${st}`, 'aria-hidden': 'true' }),
            el('span', { class: 'compat__test-item-name', text: p }),
            el('span', { class: 'compat__test-item-st', text: st }),
          ),
        );
      }),
    );

    const moreBtn = matches.length > searchLimit
      ? el('button', {
        type: 'button',
        class: 'compat__more-btn',
        text: `Show more (${fmtInt(matches.length - searchLimit)} remaining)`,
        onClick: () => {
          searchLimit += 100;
          renderBrowserList();
        },
      })
      : null;

    searchResults.replaceChildren(...[listEl, moreBtn].filter(Boolean));
  }

  let searchTimer = null;
  searchInput.addEventListener('input', () => {
    searchQuery = searchInput.value;
    searchLimit = 80;
    clearTimeout(searchTimer);
    searchTimer = setTimeout(() => renderBrowserList(), 120);
  });

  featureSelect.addEventListener('change', () => {
    featureFilter = featureSelect.value;
    searchLimit = 80;
    renderBrowserList();
  });

  // ------------------------------------------------------------------ Deep-linking & initial selection
  async function openTestFromHash({ scrollToStage = false } = {}) {
    const queryDir = new URLSearchParams(window.location.search).get('dir');
    const dirMatch = window.location.hash.match(/^#dir=(.+)$/);
    const rawDir = dirMatch ? decodeURIComponent(dirMatch[1]) : queryDir;
    if (rawDir && !/^#test=/.test(window.location.hash)) {
      const targetDir = rawDir.replace(/^\/+|\/+$/g, '');
      if (nodeByPath.has(targetDir)) {
        await selectFolder(targetDir);
        const firstItem = lastFolderData.items[0];
        if (firstItem) {
          await selectTestByPath(firstItem.entry.p, firstItem.sid, { autoRun: true, scrollOnMobile: false });
        }
        if (scrollToStage) {
          const top = root.getBoundingClientRect().top + window.scrollY - 72;
          window.scrollTo({ top: Math.max(0, top), behavior: reducedMotion() ? 'auto' : 'smooth' });
        }
        return;
      }
    }
    const hashMatch = window.location.hash.match(/^#test=(.+)$/);
    const targetPath = hashMatch ? decodeURIComponent(hashMatch[1]) : DEFAULT_TEST_PATH;
    const targetDir = targetPath.includes('/') ? targetPath.slice(0, targetPath.lastIndexOf('/')) : '';
    selectedPath = targetPath;
    if (targetDir && nodeByPath.has(targetDir)) {
      await selectFolder(targetDir);
    } else {
      await selectFolder(selectedFolderPath);
    }
    await selectTestByPath(targetPath, null, { autoRun: true, scrollOnMobile: scrollToStage });
    if (scrollToStage) {
      const top = root.getBoundingClientRect().top + window.scrollY - 72;
      window.scrollTo({ top: Math.max(0, top), behavior: reducedMotion() ? 'auto' : 'smooth' });
    }
  }

  window.addEventListener('hashchange', () => {
    if (/^#(?:test|dir)=/.test(window.location.hash)) {
      openTestFromHash({ scrollToStage: true });
    }
  });

  document.addEventListener('click', (e) => {
    const btn = e.target?.closest?.('[data-skip-test]');
    if (!btn) return;
    const targetPath = btn.getAttribute('data-skip-test');
    if (!targetPath) return;
    window.location.hash = `#test=${encodeURIComponent(targetPath)}`;
  });

  renderBrowserList();
  await openTestFromHash({ scrollToStage: false });
  // Keep initial #test= landings anchored cleanly at the top of the page.
  if (/^#test=/.test(window.location.hash) && window.scrollY > 120) {
    window.scrollTo({ top: 0, behavior: 'auto' });
  }

  window.addEventListener('pagehide', () => pool.terminateAll());
}
