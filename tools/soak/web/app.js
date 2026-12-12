// Client logic for the tinyactors soak fuel-gauge console.

const MB = (bytes) => (bytes || 0) / 1048576;
// The public watch page (tinyactors.dev/watch/) sets data-watch to the
// relay's WebSocket: read-only, fed by events instead of polling.
const WATCH = document.documentElement.dataset.watch || null;
const ESCAPES = { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' };
const esc = (value) => String(value ?? '').replace(/[&<>"']/g, (c) => ESCAPES[c]);
const fmt = (n) => Math.round(n || 0).toLocaleString();

const state = {
  status: null,
  selectedProfile: 'wasm-ecmascript',
  selectedDuration: 300,
  selectedRunID: null,
  selectedPayload: null,
  latestLoadedID: null,
  latestPayload: null,
  profilesBound: false,
};

function formatCountdown(iso) {
  if (!iso) return 'paused';
  const diffSec = Math.max(0, Math.round((new Date(iso).getTime() - Date.now()) / 1000));
  if (diffSec < 60) return `in ${diffSec}s`;
  const min = Math.floor(diffSec / 60);
  const sec = diffSec % 60;
  return `in ${min}m ${String(sec).padStart(2, '0')}s`;
}

function formatCadence(durationSec, intervalSec) {
  const dur = durationSec >= 60 ? `${Math.round(durationSec / 60)}m` : `${durationSec}s`;
  const every = intervalSec >= 60 ? `${Math.round(intervalSec / 60)}m` : `${intervalSec}s`;
  const duty = Math.min(100, Math.round((durationSec / Math.max(1, intervalSec)) * 100));
  return `${dur} every ${every} (${duty}% duty)`;
}

const MONO = 'IBM Plex Mono, monospace';
const AXIS = '#A38F76';
const fixed = (digits) => (v) => v.toLocaleString(undefined, { minimumFractionDigits: digits, maximumFractionDigits: digits });
const compact = new Intl.NumberFormat('en', { notation: 'compact', maximumFractionDigits: 1 });

// The three instrument plots. Each legend entry toggles its series, and the
// y axis rescales to the series still shown, so a small reservoir next to
// RSS, or live actors next to 500k hibernated ones, can be read on its own.
const CHARTS = [
  {
    id: 'plot-memory',
    unit: 'MB',
    series: [
      { name: 'RSS', color: '#86C4AB', get: (s) => MB(s.rssBytes), format: fixed(1) },
      { name: 'Host', color: '#D8A64E', get: (s) => MB(s.allocatedBytes), format: fixed(2) },
      { name: 'Region', color: '#B8876A', get: (s) => MB(s.regionBytes), format: fixed(2) },
      { name: 'QuickJS', color: '#C98A9A', get: (s) => MB(s.jsHeapBytes), format: fixed(2) },
      { name: 'V8', color: '#9DB6C3', get: (s) => MB(s.v8HeapBytes), format: fixed(1) },
    ],
  },
  {
    id: 'plot-latency',
    unit: 'µs',
    series: [
      { name: 'Spawn', color: '#D8A64E', get: (s) => s.spawnUs || 0, format: fixed(1) },
      { name: 'Miss lookup', color: '#86C4AB', get: (s) => s.missUs || 0, format: fixed(1) },
    ],
  },
  {
    id: 'plot-activity',
    unit: '',
    series: [
      { name: 'Events/s', color: '#86C4AB', get: (s) => s.deliveredRate || 0, format: fixed(0) },
      { name: 'Live actors', color: '#D8A64E', get: (s) => s.actors || 0, format: fixed(0) },
      { name: 'Hibernated', color: '#9DB6C3', get: (s) => s.hibernated || 0, format: fixed(0) },
    ],
  },
];
const plots = new Map(CHARTS.map((chart) => [chart.id, { chart, samples: [], hidden: new Set(), hoverX: null, geo: null }]));

// A round step near span/count: 1, 2 or 5 times a power of ten.
function niceStep(span, count) {
  const raw = Math.max(span / count, 1e-9);
  const power = 10 ** Math.floor(Math.log10(raw));
  const unit = raw / power;
  return (unit <= 1 ? 1 : unit <= 2 ? 2 : unit <= 5 ? 5 : 10) * power;
}

function axisLabel(value, step) {
  if (value >= 10000) return compact.format(value);
  return step < 1 ? value.toFixed(step < 0.1 ? 2 : 1) : Math.round(value).toLocaleString();
}

function renderPlot(id) {
  const plot = plots.get(id);
  const { chart, samples } = plot;
  const svg = document.getElementById(id);
  const W = Math.max(240, Math.round(svg.clientWidth || 560));
  const H = 184;
  svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
  const series = chart.series.filter((def) => !plot.hidden.has(def.name));
  if (!samples || samples.length < 2 || !series.length) {
    plot.geo = null;
    svg.innerHTML = `<text x="${W / 2}" y="96" text-anchor="middle" fill="${AXIS}" font-size="11.5" font-family="${MONO}">` +
      `${series.length ? 'Collecting samples…' : 'Every series is hidden'}</text>`;
    hideTip(plot);
    return;
  }
  const padL = 48;
  const padR = 14;
  const padT = 24;
  const padB = 24;
  const plotW = W - padL - padR;
  const plotH = H - padT - padB;

  let peak = 0;
  for (const sample of samples) {
    for (const def of series) {
      const v = def.get(sample);
      if (Number.isFinite(v) && v > peak) peak = v;
    }
  }
  const yStep = niceStep(peak || 1, 4);
  const maxY = Math.max(yStep, Math.ceil((peak * 1.05) / yStep) * yStep);
  const minT = samples[0].t;
  const maxT = Math.max(samples[samples.length - 1].t, minT + 1);
  const xOf = (t) => padL + ((t - minT) / (maxT - minT)) * plotW;
  const yOf = (v) => padT + plotH - (Math.max(0, v) / maxY) * plotH;
  plot.geo = { xOf, yOf, padL, padT, plotW, plotH, W, minT, maxT, series };

  const parts = [
    `<defs><linearGradient id="${id}-fill" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0%" stop-color="${series[0].color}" stop-opacity="0.22"/>` +
      `<stop offset="100%" stop-color="${series[0].color}" stop-opacity="0"/>` +
      '</linearGradient></defs>',
  ];
  for (let val = 0; val <= maxY + yStep / 2; val += yStep) {
    const y = yOf(val).toFixed(1);
    parts.push(`<line x1="${padL}" y1="${y}" x2="${W - padR}" y2="${y}" stroke="rgba(241,230,210,0.09)" stroke-width="1"/>`);
    parts.push(`<text x="${padL - 7}" y="${(Number(y) + 3).toFixed(1)}" text-anchor="end" fill="${AXIS}" ` +
      `font-size="10" font-family="${MONO}">${axisLabel(val, yStep)}</text>`);
  }
  const tStep = niceStep(maxT - minT, Math.max(2, Math.floor(plotW / 90)));
  for (let t = Math.ceil(minT / tStep) * tStep; t <= maxT; t += tStep) {
    const x = xOf(t);
    const anchor = x < padL + 12 ? 'start' : x > W - padR - 12 ? 'end' : 'middle';
    parts.push(`<line x1="${x.toFixed(1)}" y1="${padT + plotH}" x2="${x.toFixed(1)}" y2="${padT + plotH + 4}" stroke="${AXIS}" stroke-opacity="0.5"/>`);
    parts.push(`<text x="${x.toFixed(1)}" y="${H - 6}" text-anchor="${anchor}" fill="${AXIS}" font-size="10" font-family="${MONO}">${Math.round(t)}s</text>`);
  }
  if (chart.unit) {
    parts.push(`<text x="${padL - 7}" y="11" text-anchor="end" fill="${AXIS}" font-size="9.5" font-family="${MONO}">${chart.unit}</text>`);
  }

  const baseY = (padT + plotH).toFixed(1);
  const pointsOf = (def) => samples.map((sample) => `${xOf(sample.t).toFixed(1)},${yOf(def.get(sample)).toFixed(1)}`).join(' ');
  parts.push(`<polygon fill="url(#${id}-fill)" points="${xOf(minT).toFixed(1)},${baseY} ${pointsOf(series[0])} ${xOf(maxT).toFixed(1)},${baseY}"/>`);
  for (const def of series) {
    parts.push(`<polyline fill="none" stroke="${def.color}" stroke-width="1.75" stroke-linejoin="round" points="${pointsOf(def)}"/>`);
  }
  parts.push('<g class="plot-hover"></g>');
  svg.innerHTML = parts.join('');
  renderHover(plot);
}

function tipOf(plot) {
  const panel = document.getElementById(plot.chart.id).closest('.plot-panel');
  let tip = panel.querySelector('.plot-tip');
  if (!tip) {
    tip = document.createElement('div');
    tip.className = 'plot-tip';
    tip.hidden = true;
    panel.append(tip);
  }
  return tip;
}

function hideTip(plot) {
  tipOf(plot).hidden = true;
}

// The crosshair and the tooltip at the sample nearest the pointer, kept
// across live updates while the pointer stays on the plot.
function renderHover(plot) {
  const svg = document.getElementById(plot.chart.id);
  const layer = svg.querySelector('.plot-hover');
  if (plot.hoverX === null || !plot.geo || !layer) {
    if (layer) layer.innerHTML = '';
    hideTip(plot);
    return;
  }
  const { xOf, yOf, padT, plotH, W, series } = plot.geo;
  let nearest = plot.samples[0];
  for (const sample of plot.samples) {
    if (Math.abs(xOf(sample.t) - plot.hoverX) < Math.abs(xOf(nearest.t) - plot.hoverX)) nearest = sample;
  }
  const x = xOf(nearest.t);
  layer.innerHTML =
    `<line x1="${x.toFixed(1)}" y1="${padT}" x2="${x.toFixed(1)}" y2="${padT + plotH}" stroke="rgba(241,230,210,0.45)" stroke-dasharray="3 3"/>` +
    series.map((def) => `<circle cx="${x.toFixed(1)}" cy="${yOf(def.get(nearest)).toFixed(1)}" r="3.5" ` +
      `fill="${def.color}" stroke="#120D09" stroke-width="1.5"/>`).join('');

  const tip = tipOf(plot);
  const unit = plot.chart.unit ? ` ${plot.chart.unit}` : '';
  tip.innerHTML = `<div class="plot-tip__time">t = ${Math.round(nearest.t)}s</div>` +
    series.map((def) => `<div class="plot-tip__row"><i style="background:${def.color}"></i>` +
      `<span>${def.name}</span><b>${def.format(def.get(nearest))}${unit}</b></div>`).join('');
  tip.hidden = false;
  const box = svg.getBoundingClientRect();
  const panelBox = svg.closest('.plot-panel').getBoundingClientRect();
  const left = box.left - panelBox.left + x;
  const flip = x > W * 0.6;
  tip.style.left = `${left + (flip ? -12 : 12)}px`;
  tip.style.transform = flip ? 'translateX(-100%)' : 'none';
  tip.style.top = `${box.top - panelBox.top + 8}px`;
}

function bindPlots() {
  for (const plot of plots.values()) {
    const svg = document.getElementById(plot.chart.id);
    const legend = svg.closest('.plot-panel').querySelector('.plot-legend');
    legend.innerHTML = plot.chart.series.map((def) =>
      `<button type="button" data-series="${def.name}" aria-pressed="true" title="Show or hide ${def.name}">` +
      `<i style="background:${def.color}"></i>${def.name}</button>`).join('');
    legend.addEventListener('click', (ev) => {
      const button = ev.target.closest('button[data-series]');
      if (!button) return;
      const name = button.dataset.series;
      if (plot.hidden.has(name)) plot.hidden.delete(name);
      else plot.hidden.add(name);
      button.setAttribute('aria-pressed', String(!plot.hidden.has(name)));
      renderPlot(plot.chart.id);
    });
    const move = (ev) => {
      plot.hoverX = ev.clientX - svg.getBoundingClientRect().left;
      renderHover(plot);
    };
    svg.addEventListener('pointermove', move);
    svg.addEventListener('pointerdown', move);
    svg.addEventListener('pointerleave', () => {
      plot.hoverX = null;
      renderHover(plot);
    });
    new ResizeObserver(() => renderPlot(plot.chart.id)).observe(svg);
  }
}

function renderGauges(sample) {
  const set = (id, text) => { document.getElementById(id).textContent = text; };
  if (!sample) {
    set('g-actors', '—');
    set('g-actors-sub', 'hibernated —');
    set('g-lifetimes', '—');
    set('g-spawned', '— spawned');
    set('g-region', '—');
    set('g-host', 'host —');
    set('g-rss', '—');
    set('g-heaps', 'js — · v8 —');
    set('g-spawn', '—');
    set('g-miss', 'miss — · probe —');
    set('g-rate', '—');
    set('g-faults', 'faults — · errors —');
    return;
  }
  set('g-actors', `${fmt(sample.actors)} / ${fmt(sample.actorsCap)}`);
  set('g-actors-sub', `hibernated ${fmt(sample.hibernated)} · store ${fmt(sample.storeEntries)}`);
  set('g-lifetimes', `${Number(sample.lifetimes || 0).toFixed(1)}x pop`);
  set('g-spawned', `${fmt(sample.spawned)} spawned (+${fmt(sample.spawnRate)}/s)`);
  set('g-region', `${MB(sample.regionBytes).toFixed(2)} MB`);
  set('g-host', `host ${MB(sample.allocatedBytes).toFixed(2)} MB (peak ${MB(sample.allocatedPeak).toFixed(2)})`);
  set('g-rss', `${MB(sample.rssBytes).toFixed(1)} MB`);
  set('g-heaps', `js ${MB(sample.jsHeapBytes).toFixed(2)} MB · v8 ${MB(sample.v8HeapBytes).toFixed(1)} MB`);
  set('g-spawn', `${Number(sample.spawnUs || 0).toFixed(1)} µs`);
  set('g-miss', `miss ${Number(sample.missUs || 0).toFixed(1)} µs · probe ${Number(sample.probeMs || 0).toFixed(1)} ms`);
  set('g-rate', `${fmt(sample.deliveredRate)} ev/s`);
  set('g-faults', `faults ${fmt(sample.faults)} · errors ${fmt(sample.errors)}`);
}

function renderCharts(samples) {
  for (const [id, plot] of plots) {
    plot.samples = samples || [];
    renderPlot(id);
  }
}

function renderChecks(run) {
  const section = document.getElementById('checks-section');
  const grid = document.getElementById('checks-grid');
  const verdict = document.getElementById('checks-verdict');
  if (!run || !run.checks || !run.checks.length) {
    section.hidden = true;
    return;
  }
  section.hidden = false;
  const passed = run.checks.filter((c) => c.ok).length;
  verdict.textContent = `${passed} / ${run.checks.length} passed`;
  grid.innerHTML = run.checks.map((c) => `
    <div class="check-item ${c.ok ? '' : 'check-item--fail'}">
      <span>${esc(c.name)}</span>
      <span class="check-item__detail">${esc(c.detail)}</span>
    </div>
  `).join('');
}

function renderLogs(lines) {
  const list = lines || [];
  document.getElementById('log-count').textContent = `${list.length} lines`;
  document.getElementById('logs').textContent = list.join('\n') || 'Waiting for samples…';
}

function renderProfiles(profiles) {
  if (state.profilesBound || !profiles) return;
  state.profilesBound = true;
  const seg = document.getElementById('profile-seg');
  seg.innerHTML = profiles.map((p) => `
    <button type="button" data-profile="${esc(p.id)}" aria-pressed="${p.id === state.selectedProfile}">
      ${esc(p.shortLabel || p.id)}
    </button>
  `).join('');
  seg.addEventListener('click', (ev) => {
    const btn = ev.target.closest('button[data-profile]');
    if (!btn) return;
    state.selectedProfile = btn.dataset.profile;
    for (const b of seg.querySelectorAll('button')) {
      b.setAttribute('aria-pressed', String(b === btn));
    }
  });
}

function render() {
  const d = state.status;
  if (!d) return;

  renderProfiles(d.profiles);
  const slot = (profile, stream) => (stream === 'release' ? `${profile} @ v${d.release}` : profile);
  const next = slot(d.nextProfile, d.nextStream);
  const running = d.active ? slot(d.active.profile, d.active.stream) : '';
  document.getElementById('sha-chip').textContent = d.release ? `sha ${d.sha} · release v${d.release}` : `sha ${d.sha}`;
  document.getElementById('totals-chip').textContent = `${d.totals?.passed ?? 0} pass · ${d.totals?.failed ?? 0} fail`;
  const host = d.host || {};
  document.getElementById('host-meta').textContent = host.freeMemMB === undefined
    ? `${host.hostname ?? '…'} · ${host.cpus ?? '?'} CPU · ${fmt(host.totalMemMB)} MB`
    : `${host.hostname} · ${host.cpus} CPU (load ${host.load1m}) · ${host.freeMemMB}/${host.totalMemMB} MB free`;
  const nextNote = d.active
    ? `running ${running}`
    : d.paused
      ? 'schedule paused'
      : `next ${next} ${formatCountdown(d.nextRunAt)}`;
  document.getElementById('cadence-meta').textContent = `${formatCadence(d.durationSec, d.intervalSec)} · ${nextNote}`;
  document.getElementById('pause-btn').textContent = d.paused ? 'Resume schedule' : 'Pause schedule';

  const statusChip = document.getElementById('status-chip');
  const statusText = document.getElementById('status-text');
  if (d.paused) {
    statusChip.dataset.tone = 'idle';
    statusText.textContent = 'paused';
  } else if (d.active) {
    statusChip.dataset.tone = 'running';
    statusText.textContent = `running ${running}`;
  } else {
    statusChip.dataset.tone = 'idle';
    statusText.textContent = `idle · next ${formatCountdown(d.nextRunAt)}`;
  }

  const badge = document.getElementById('console-mode');
  const liveBtn = document.getElementById('live-btn');

  if (state.selectedRunID && state.selectedPayload) {
    const r = state.selectedPayload.run;
    liveBtn.hidden = false;
    badge.textContent = r.ok ? 'SAVED · PASS' : 'SAVED · FAIL';
    badge.dataset.mode = r.ok ? 'live' : 'fail';
    document.getElementById('console-title').textContent = r.label || r.profile;
    document.getElementById('console-sub').textContent =
      `sha ${r.sha} · ${r.duration}s · ${fmt(r.spawned)} spawned (${r.lifetimes}x pop)`;
    document.getElementById('progress-fill').style.width = '100%';
    const samples = state.selectedPayload.samples || [];
    renderGauges(samples[samples.length - 1]);
    renderCharts(samples);
    renderChecks(r);
    renderLogs(state.selectedPayload.logs);
  } else {
    liveBtn.hidden = true;
    renderChecks(null);
    if (d.active) {
      const a = d.active;
      const elapsed = a.latest ? a.latest.t : 0;
      const pct = Math.min(100, (elapsed / Math.max(1, a.targetDuration)) * 100);
      badge.textContent = 'LIVE';
      badge.dataset.mode = 'live';
      document.getElementById('console-title').textContent = a.label || a.profile;
      document.getElementById('console-sub').textContent =
        `${Math.round(elapsed)}s / ${a.targetDuration}s · pop ${fmt(a.population)}`;
      document.getElementById('progress-fill').style.width = `${pct.toFixed(1)}%`;
      renderGauges(a.latest);
      renderCharts(a.samples);
      renderLogs(a.logs);
    } else {
      badge.textContent = d.paused ? 'PAUSED' : 'IDLE';
      badge.dataset.mode = 'idle';
      const last = state.latestPayload;
      if (last && last.run) {
        document.getElementById('console-title').textContent =
          `Last run · ${last.run.label || last.run.profile} (${last.run.ok ? 'PASS' : 'FAIL'})`;
        document.getElementById('console-sub').textContent = d.paused
          ? 'Schedule paused'
          : `CPU idle · next ${next} ${formatCountdown(d.nextRunAt)}`;
        document.getElementById('progress-fill').style.width = '100%';
        const samples = last.samples || [];
        renderGauges(samples[samples.length - 1]);
        renderCharts(samples);
        renderChecks(last.run);
        renderLogs(last.logs);
      } else {
        document.getElementById('console-title').textContent = d.paused
          ? 'Schedule paused'
          : `Resting until ${next} (${formatCountdown(d.nextRunAt)})`;
        document.getElementById('console-sub').textContent = 'CPU idle between scheduled runs';
        document.getElementById('progress-fill').style.width = '0%';
        renderGauges(null);
        renderCharts([]);
        renderLogs([]);
      }
    }
  }

  const tbody = document.getElementById('runs-body');
  if (!d.runs.length) {
    tbody.innerHTML = '<tr><td colspan="11" class="ledger__empty">No completed runs yet — first run is in progress.</td></tr>';
  } else {
    tbody.innerHTML = d.runs.map((r) => `
      <tr class="clickable ${state.selectedRunID === r.id ? 'selected' : ''}" data-id="${esc(r.id)}">
        <td><span class="verdict-pill ${r.ok ? 'verdict-pill--pass' : 'verdict-pill--fail'}">${r.ok ? 'PASS' : 'FAIL'}</span></td>
        <td>${esc(r.shortLabel || r.profile)}</td>
        <td class="mono">${esc(r.sha)}</td>
        <td class="mono">${esc(r.duration)}s</td>
        <td class="mono">${esc(r.lifetimes)}x (${fmt(r.spawned)})</td>
        <td class="mono">${esc(r.regionMB)} MB</td>
        <td class="mono">${esc(r.jsHeapMB)} MB</td>
        <td class="mono">${esc(r.rssMB)} MB</td>
        <td class="mono">${esc(r.earlySpawnUs)} → ${esc(r.lateSpawnUs)}</td>
        <td class="mono">${esc(r.earlyMissUs)} → ${esc(r.lateMissUs)}</td>
        <td class="mono">${new Date(r.finishedAt).toLocaleTimeString()}</td>
      </tr>
    `).join('');
  }
}

async function poll() {
  try {
    const res = await fetch('/api/status');
    if (res.ok) {
      state.status = await res.json();
      const newest = state.status.runs?.[0]?.id;
      if (newest && newest !== state.latestLoadedID && !state.status.active) {
        state.latestLoadedID = newest;
        const seriesRes = await fetch(`/api/runs/${encodeURIComponent(newest)}`);
        if (seriesRes.ok) state.latestPayload = await seriesRes.json();
      }
      render();
    }
  } catch {
    // retry on next interval
  }
}

function bindControls() {
  if (WATCH) {
    for (const selector of ['.control-bar', '.log-drawer']) document.querySelector(selector).hidden = true;
    document.querySelector('.brand__sub').textContent = 'watch';
  }
  const durSeg = document.getElementById('duration-seg');
  durSeg.addEventListener('click', (ev) => {
    const btn = ev.target.closest('button[data-duration]');
    if (!btn) return;
    state.selectedDuration = Number(btn.dataset.duration);
    for (const b of durSeg.querySelectorAll('button')) {
      b.setAttribute('aria-pressed', String(b === btn));
    }
  });

  document.getElementById('trigger-btn').addEventListener('click', async () => {
    state.selectedRunID = null;
    state.selectedPayload = null;
    await fetch('/api/trigger', {
      method: 'POST',
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ profile: state.selectedProfile, duration: state.selectedDuration }),
    });
    await poll();
  });

  document.getElementById('pause-btn').addEventListener('click', async () => {
    const endpoint = state.status?.paused ? '/api/resume' : '/api/pause';
    await fetch(endpoint, { method: 'POST' });
    await poll();
  });

  document.getElementById('live-btn').addEventListener('click', () => {
    state.selectedRunID = null;
    state.selectedPayload = null;
    render();
  });

  document.getElementById('runs-body').addEventListener('click', async (ev) => {
    const tr = ev.target.closest('tr[data-id]');
    if (!tr) return;
    if (WATCH) return watch.open(tr.dataset.id);
    const res = await fetch(`/api/runs/${encodeURIComponent(tr.dataset.id)}`);
    if (res.ok) {
      state.selectedRunID = tr.dataset.id;
      state.selectedPayload = await res.json();
      render();
    }
  });

  const themeBtn = document.getElementById('theme-btn');
  const applyTheme = (theme) => {
    document.documentElement.dataset.theme = theme;
    themeBtn.textContent = theme === 'dark' ? 'Vellum' : 'Dark';
    localStorage.setItem('ta-soak-theme', theme);
  };
  const saved = localStorage.getItem('ta-soak-theme');
  applyTheme(saved || (window.matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light'));
  themeBtn.addEventListener('click', () => {
    applyTheme(document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark');
  });
}

// The watch page's feed: the relay's state, then each event as it happens.
// A lost connection comes back after 1 s, doubling to 60 s.
const watch = {
  status: null,
  runs: [],
  active: null,
  series: new Map(),
  wanted: null,
  socket: null,
  delay: 1000,

  connect() {
    const socket = new WebSocket(WATCH);
    this.socket = socket;
    socket.addEventListener('open', () => { this.delay = 1000; });
    socket.addEventListener('message', (ev) => {
      try { this.receive(JSON.parse(ev.data)); } catch { /* a frame we cannot read */ }
    });
    socket.addEventListener('close', () => {
      document.getElementById('status-text').textContent = 'reconnecting';
      setTimeout(() => this.connect(), this.delay);
      this.delay = Math.min(60_000, this.delay * 2);
    });
  },

  receive(m) {
    if (m.t === 'waiting') {
      document.getElementById('status-text').textContent = 'waiting for the soak';
      return;
    }
    if (m.t === 'state') {
      this.status = m.status;
      this.runs = m.runs;
      this.active = m.active;
      if (m.latest) this.finished(m.latest.run, m.latest.samples);
    } else if (m.t === 'status') {
      this.status = m.status;
    } else if (m.t === 'start') {
      this.active = { run: m.run, samples: [] };
    } else if (m.t === 'sample') {
      if (this.active?.run.id === m.id) this.active.samples.push(m.s);
    } else if (m.t === 'end') {
      this.runs = [m.run, ...this.runs.filter((r) => r.id !== m.run.id)].slice(0, 50);
      this.active = null;
      this.finished(m.run, m.samples);
    } else if (m.t === 'abort') {
      if (this.active?.run.id === m.id) this.active = null;
    } else if (m.t === 'series') {
      if (!m.missing) this.series.set(m.id, { run: m.run, samples: m.samples, logs: [] });
      if (m.id === this.wanted) this.show(m.id);
    }
    if (!this.status) return;
    const active = this.active;
    state.status = {
      ...this.status,
      runs: this.runs,
      active: active ? { ...active.run, samples: active.samples, latest: active.samples.at(-1) || null, logs: [] } : null,
    };
    render();
  },

  finished(run, samples) {
    const payload = { run, samples, logs: [] };
    this.series.set(run.id, payload);
    state.latestLoadedID = run.id;
    state.latestPayload = payload;
  },

  open(id) {
    this.wanted = id;
    if (this.series.has(id)) return this.show(id);
    if (this.socket?.readyState === 1) this.socket.send(JSON.stringify({ t: 'series', id }));
  },

  show(id) {
    const payload = this.series.get(id);
    if (!payload) return;
    state.selectedRunID = id;
    state.selectedPayload = payload;
    render();
  },
};

bindPlots();
bindControls();
if (WATCH) {
  watch.connect();
  setInterval(() => state.status && render(), 1000); // countdowns
} else {
  poll();
  setInterval(poll, 1500);
}
