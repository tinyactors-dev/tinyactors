// Client logic for the tinyactors soak fuel-gauge console.

const MB = (bytes) => (bytes || 0) / 1048576;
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

function renderPlot(svgID, samples, series) {
  const svg = document.getElementById(svgID);
  if (!samples || samples.length < 2) {
    svg.innerHTML =
      '<text x="280" y="96" text-anchor="middle" fill="#A38F76" font-size="11.5" font-family="IBM Plex Mono, monospace">Collecting samples…</text>';
    return;
  }
  const W = 560;
  const H = 184;
  const padL = 44;
  const padR = 12;
  const padT = 14;
  const padB = 24;
  const plotW = W - padL - padR;
  const plotH = H - padT - padB;

  let maxY = 1;
  for (const s of samples) {
    for (const def of series) {
      const v = def.get(s);
      if (Number.isFinite(v) && v > maxY) maxY = v;
    }
  }
  maxY *= 1.12;
  const minT = samples[0].t;
  const maxT = Math.max(samples[samples.length - 1].t, minT + 1);
  const xOf = (t) => padL + ((t - minT) / (maxT - minT)) * plotW;
  const yOf = (v) => padT + plotH - (Math.max(0, v) / maxY) * plotH;

  const parts = [
    `<defs><linearGradient id="${svgID}-fill" x1="0" y1="0" x2="0" y2="1">` +
      `<stop offset="0%" stop-color="${series[0].color}" stop-opacity="0.22"/>` +
      `<stop offset="100%" stop-color="${series[0].color}" stop-opacity="0"/>` +
      '</linearGradient></defs>',
  ];

  for (let i = 0; i <= 3; i++) {
    const val = (maxY * i) / 3;
    const y = yOf(val);
    parts.push(
      `<line x1="${padL}" y1="${y.toFixed(1)}" x2="${W - padR}" y2="${y.toFixed(1)}" ` +
      'stroke="rgba(241,230,210,0.09)" stroke-width="1"/>',
    );
    const label = maxY >= 100 ? Math.round(val) : val.toFixed(1);
    parts.push(
      `<text x="${padL - 7}" y="${(y + 3).toFixed(1)}" text-anchor="end" fill="#A38F76" ` +
      `font-size="10" font-family="IBM Plex Mono, monospace">${label}</text>`,
    );
  }
  parts.push(
    `<text x="${padL}" y="${H - 6}" fill="#A38F76" font-size="10" font-family="IBM Plex Mono, monospace">${Math.round(minT)}s</text>`,
  );
  parts.push(
    `<text x="${W - padR}" y="${H - 6}" text-anchor="end" fill="#A38F76" font-size="10" font-family="IBM Plex Mono, monospace">${Math.round(maxT)}s</text>`,
  );

  // Subtle area under the primary series
  const primaryPts = samples.map((s) => `${xOf(s.t).toFixed(1)},${yOf(series[0].get(s)).toFixed(1)}`).join(' ');
  const baseY = (padT + plotH).toFixed(1);
  parts.push(
    `<polygon fill="url(#${svgID}-fill)" points="${xOf(minT).toFixed(1)},${baseY} ${primaryPts} ${xOf(maxT).toFixed(1)},${baseY}"/>`,
  );

  for (const def of series) {
    const pts = samples.map((s) => `${xOf(s.t).toFixed(1)},${yOf(def.get(s)).toFixed(1)}`).join(' ');
    parts.push(`<polyline fill="none" stroke="${def.color}" stroke-width="1.75" points="${pts}"/>`);
  }
  svg.innerHTML = parts.join('');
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
  renderPlot('plot-memory', samples, [
    { color: '#86C4AB', get: (s) => MB(s.rssBytes) },
    { color: '#D8A64E', get: (s) => MB(s.allocatedBytes) },
    { color: '#B8876A', get: (s) => MB(s.regionBytes) },
    { color: '#C98A9A', get: (s) => MB(s.jsHeapBytes) },
    { color: '#9DB6C3', get: (s) => MB(s.v8HeapBytes) },
  ]);
  renderPlot('plot-latency', samples, [
    { color: '#D8A64E', get: (s) => s.spawnUs || 0 },
    { color: '#86C4AB', get: (s) => s.missUs || 0 },
  ]);
  renderPlot('plot-activity', samples, [
    { color: '#86C4AB', get: (s) => s.deliveredRate || 0 },
    { color: '#D8A64E', get: (s) => s.actors || 0 },
    { color: '#9DB6C3', get: (s) => s.hibernated || 0 },
  ]);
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
      <span>${c.name}</span>
      <span class="check-item__detail">${c.detail}</span>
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
    <button type="button" data-profile="${p.id}" aria-pressed="${p.id === state.selectedProfile}">
      ${p.shortLabel || p.id}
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
  document.getElementById('totals-chip').textContent = `${d.totals.passed} pass · ${d.totals.failed} fail`;
  document.getElementById('host-meta').textContent =
    `${d.host.hostname} · ${d.host.cpus} CPU (load ${d.host.load1m}) · ${d.host.freeMemMB}/${d.host.totalMemMB} MB free`;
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
      <tr class="clickable ${state.selectedRunID === r.id ? 'selected' : ''}" data-id="${r.id}">
        <td><span class="verdict-pill ${r.ok ? 'verdict-pill--pass' : 'verdict-pill--fail'}">${r.ok ? 'PASS' : 'FAIL'}</span></td>
        <td>${r.shortLabel || r.profile}</td>
        <td class="mono">${r.sha}</td>
        <td class="mono">${r.duration}s</td>
        <td class="mono">${r.lifetimes}x (${fmt(r.spawned)})</td>
        <td class="mono">${r.regionMB} MB</td>
        <td class="mono">${r.jsHeapMB} MB</td>
        <td class="mono">${r.rssMB} MB</td>
        <td class="mono">${r.earlySpawnUs} → ${r.lateSpawnUs}</td>
        <td class="mono">${r.earlyMissUs} → ${r.lateMissUs}</td>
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

bindControls();
poll();
setInterval(poll, 1500);
