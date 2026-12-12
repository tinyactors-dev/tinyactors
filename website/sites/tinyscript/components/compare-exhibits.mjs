// Per-competitor interactive exhibits for /compare/<engine>/ pages.
// Shares isometric and packet-motion primitives across all 8 engines while
// giving each comparison the animation that makes its deepest contrast clear.
// All published measurements come from the build-time <script type="application/json"
// data-exhibit-facts> island (missing keys throw loudly; no hardcoded fallbacks).

function loadExhibitFacts(el) {
  const node = el.querySelector('script[type="application/json"][data-exhibit-facts]')
    || document.querySelector('script[type="application/json"][data-exhibit-facts]');
  if (!node || !node.textContent.trim()) {
    throw new Error('Missing build-time <script type="application/json" data-exhibit-facts> island');
  }
  const data = JSON.parse(node.textContent);
  if (!data || !data.facts || !data.sessionMemory || !data.roundRobin) {
    throw new Error('Malformed data-exhibit-facts JSON: expected facts, sessionMemory, and roundRobin');
  }
  const fact = (key) => {
    const val = data.facts[key];
    if (typeof val !== 'string' || !val.length) {
      throw new Error(`Missing build-time fact: ${key}`);
    }
    return val;
  };
  const mem = (id) => {
    const row = data.sessionMemory[id];
    if (
      !row
      || typeof row.idleKiB !== 'number'
      || typeof row.baseKiB !== 'number'
      || typeof row.heapMultiplier !== 'number'
    ) {
      throw new Error(`Missing build-time sessionMemory entry: ${id}`);
    }
    return row;
  };
  const rr = (id) => {
    const row = data.roundRobin[id];
    if (!row || typeof row.bytesPerInstance !== 'number') {
      throw new Error(`Missing build-time roundRobin entry: ${id}`);
    }
    return row;
  };
  const ibexBench = () => {
    const b = data.ibexBench;
    if (!b || !b.coldBoot || !Array.isArray(b.libs) || !b.libs.length) {
      throw new Error('Missing build-time ibexBench dataset in data-exhibit-facts');
    }
    return b;
  };
  return { fact, mem, rr, ibexBench };
}

function fmtBytes(kib) {
  if (kib === 0) return '0 B';
  if (kib < 1024) return `${Math.round(kib)} KiB`;
  if (kib < 1024 * 1024) return `${(kib / 1024).toFixed(kib < 10240 ? 1 : 0)} MiB`;
  return `${(kib / (1024 * 1024)).toFixed(1)} GiB`;
}

function easeInOut(t) {
  return t < 0.5 ? 2 * t * t : 1 - Math.pow(-2 * t + 2, 2) / 2;
}

function quadBezier(p0, p1, p2, t) {
  const u = 1 - t;
  return [
    u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0],
    u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1],
  ];
}

function prepCanvas(cv) {
  const dpr = Math.min(devicePixelRatio || 1, 2);
  const W = cv.clientWidth || 440;
  const H = cv.clientHeight || 220;
  if (cv.width !== W * dpr || cv.height !== H * dpr) {
    cv.width = W * dpr;
    cv.height = H * dpr;
  }
  const ctx = cv.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, W, H);
  return { ctx, W, H };
}

function drawGrid(ctx, W, H) {
  ctx.strokeStyle = 'rgba(241, 230, 210, 0.055)';
  ctx.lineWidth = 1;
  for (let i = -6; i <= 6; i++) {
    ctx.beginPath();
    ctx.moveTo(W * 0.45 + i * 28 - 90, H * 0.78 - i * 12);
    ctx.lineTo(W * 0.45 + i * 28 + 90, H * 0.78 - i * 12 + 78);
    ctx.stroke();
  }
}

function drawIsoBox(ctx, x, y, w, h, d, topC, leftC, rightC, alpha = 1) {
  ctx.save();
  ctx.globalAlpha = alpha;
  ctx.beginPath();
  ctx.moveTo(x, y - d);
  ctx.lineTo(x + w, y - d + h * 0.5);
  ctx.lineTo(x, y - d + h);
  ctx.lineTo(x - w, y - d + h * 0.5);
  ctx.closePath();
  ctx.fillStyle = topC;
  ctx.fill();

  ctx.beginPath();
  ctx.moveTo(x - w, y - d + h * 0.5);
  ctx.lineTo(x, y - d + h);
  ctx.lineTo(x, y + h);
  ctx.lineTo(x - w, y + h * 0.5);
  ctx.closePath();
  ctx.fillStyle = leftC;
  ctx.fill();

  ctx.beginPath();
  ctx.moveTo(x + w, y - d + h * 0.5);
  ctx.lineTo(x, y - d + h);
  ctx.lineTo(x, y + h);
  ctx.lineTo(x + w, y + h * 0.5);
  ctx.closePath();
  ctx.fillStyle = rightC;
  ctx.fill();
  ctx.restore();
}

function drawPacketDot(ctx, x, y, r, color = '#f0db4f', alpha = 1) {
  ctx.save();
  ctx.globalAlpha = alpha;
  const g = ctx.createRadialGradient(x, y, 0.5, x, y, r * 3.2);
  g.addColorStop(0, color);
  g.addColorStop(0.45, color + '88');
  g.addColorStop(1, color + '00');
  ctx.fillStyle = g;
  ctx.beginPath();
  ctx.arc(x, y, r * 3.2, 0, Math.PI * 2);
  ctx.fill();
  ctx.fillStyle = '#fff9d6';
  ctx.beginPath();
  ctx.arc(x, y, r, 0, Math.PI * 2);
  ctx.fill();
  ctx.restore();
}

function drawDatabase(ctx, sx, sy, storedCount, pulse, active, diskSubLabel = null) {
  ctx.save();
  ctx.strokeStyle = `rgba(240, 219, 79, ${0.18 + pulse * 0.45})`;
  ctx.lineWidth = 1.5;
  ctx.beginPath();
  ctx.ellipse(sx, sy + 18, 30 + pulse * 8, 12 + pulse * 3, 0, 0, Math.PI * 2);
  ctx.stroke();

  for (let layer = 0; layer < 3; layer++) {
    const ly = sy + 8 - layer * 13;
    const lit = active || layer === 0;
    drawIsoBox(
      ctx,
      sx,
      ly,
      24,
      14,
      8,
      lit ? '#3a4a42' : '#26211c',
      lit ? '#1f3b30' : '#1b1713',
      lit ? '#152921' : '#14100d',
      1
    );
    ctx.strokeStyle = active
      ? `rgba(240, 219, 79, ${0.45 + pulse * 0.45})`
      : 'rgba(95, 174, 143, 0.35)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(sx - 22, ly - 1);
    ctx.lineTo(sx, ly + 6);
    ctx.lineTo(sx + 22, ly - 1);
    ctx.stroke();
  }

  ctx.fillStyle = active ? '#f0db4f' : '#a99b88';
  ctx.font = '700 10px ui-monospace, monospace';
  ctx.textAlign = 'center';
  ctx.fillText('DATABASE', sx, sy - 36);
  ctx.fillStyle = '#cbbba2';
  ctx.font = '600 9.5px ui-monospace, monospace';
  const subText = diskSubLabel !== null
    ? diskSubLabel
    : (storedCount > 0 ? `${storedCount.toLocaleString()} on disk` : '0 on disk');
  ctx.fillText(subText, sx, sy + 38);
  ctx.restore();
}

// Shared tinyscript side: shared base + sessions hopping to DATABASE
function drawTinyscriptRealms(ctx, W, H, state, time, reduced, baseLabel, diskSubLabel = null) {
  const { n, hibernated, transitionStart } = state;
  const coreX = W * 0.13;
  const coreY = H * 0.56;
  drawIsoBox(ctx, coreX, coreY, 22, 16, 16, '#f0db4f', '#c9b434', '#9e8c22');
  ctx.fillStyle = '#f0db4f';
  ctx.font = '700 9px ui-monospace, monospace';
  ctx.textAlign = 'center';
  ctx.fillText(`${baseLabel} BASE`, coreX, coreY + 34);

  const storeX = W * 0.85;
  const storeY = H * 0.52;
  const hopX = W * 0.53;
  const hopY = H * 0.69;

  ctx.save();
  ctx.setLineDash([4, 5]);
  ctx.strokeStyle = hibernated ? 'rgba(240, 219, 79, 0.24)' : 'rgba(95, 174, 143, 0.18)';
  ctx.lineWidth = 1.1;
  ctx.beginPath();
  ctx.moveTo(hopX, hopY);
  ctx.quadraticCurveTo(W * 0.7, H * 0.26, storeX - 20, storeY - 6);
  ctx.stroke();
  ctx.beginPath();
  ctx.moveTo(storeX - 20, storeY + 10);
  ctx.quadraticCurveTo(W * 0.7, H * 0.86, hopX, hopY + 6);
  ctx.stroke();
  ctx.restore();

  const cells = Math.min(30, Math.max(4, Math.round(Math.pow(n, 0.37))));
  const perRow = 6;
  const elapsed = Math.max(0, (time - transitionStart) / 1000);
  let arrivedCount = 0;
  state.storePulse *= 0.92;

  for (let i = 0; i < cells; i++) {
    const gx = i % perRow;
    const gy = Math.floor(i / perRow);
    const depth = gy / Math.max(1, Math.ceil(cells / perRow) - 1);
    const bx = W * 0.3 + gx * 22 + (gy - 1.5) * 6;
    const by = H * 0.28 + gy * 20;
    const scale = 0.75 + depth * 0.42;
    const delay = (i / Math.max(1, cells)) * 0.95;
    const dur = 1.15;
    const rawT = reduced ? 1 : Math.min(1, Math.max(0, (elapsed - delay) / dur));

    if (hibernated) {
      if (rawT < 1) {
        if (rawT < 0.42) {
          const p = easeInOut(rawT / 0.42);
          const [x, y] = quadBezier([bx, by], [(bx + hopX) * 0.5, Math.min(by, hopY) - 34], [hopX, hopY], p);
          const shrink = 1 - p * 0.75;
          drawIsoBox(ctx, x, y, 6.2 * scale * shrink, 4.4 * scale * shrink, 4.4 * scale * shrink, '#f0db4f', '#5fae8f', '#194d3d', 1 - p * 0.2);
          if (p > 0.55) drawPacketDot(ctx, x, y, 2.8, '#f0db4f', (p - 0.55) / 0.45);
        } else {
          const p = easeInOut((rawT - 0.42) / 0.58);
          const [x, y] = quadBezier([hopX, hopY], [W * 0.7, H * 0.26], [storeX - 6, storeY - 4], p);
          const [tx, ty] = quadBezier([hopX, hopY], [W * 0.7, H * 0.26], [storeX - 6, storeY - 4], Math.max(0, p - 0.1));
          ctx.strokeStyle = 'rgba(240, 219, 79, 0.55)';
          ctx.lineWidth = 2;
          ctx.beginPath(); ctx.moveTo(tx, ty); ctx.lineTo(x, y); ctx.stroke();
          drawPacketDot(ctx, x, y, 3.0, '#f0db4f', 1);
          if (p > 0.92) state.storePulse = Math.min(1, state.storePulse + 0.35);
        }
      } else {
        arrivedCount++;
        ctx.fillStyle = 'rgba(241, 230, 210, 0.08)';
        ctx.beginPath();
        ctx.arc(bx, by, 1.5, 0, Math.PI * 2);
        ctx.fill();
      }
    } else {
      const isWaking = transitionStart > 0 && rawT < 1;
      if (isWaking) {
        if (rawT < 0.55) {
          const p = easeInOut(rawT / 0.55);
          const [x, y] = quadBezier([storeX - 6, storeY + 6], [W * 0.7, H * 0.86], [hopX, hopY], p);
          const [tx, ty] = quadBezier([storeX - 6, storeY + 6], [W * 0.7, H * 0.86], [hopX, hopY], Math.max(0, p - 0.1));
          ctx.strokeStyle = 'rgba(123, 227, 176, 0.55)';
          ctx.lineWidth = 2;
          ctx.beginPath(); ctx.moveTo(tx, ty); ctx.lineTo(x, y); ctx.stroke();
          drawPacketDot(ctx, x, y, 3.0, '#7be3b0', 1);
        } else {
          const p = easeInOut((rawT - 0.55) / 0.45);
          const [x, y] = quadBezier([hopX, hopY], [(bx + hopX) * 0.5, Math.min(by, hopY) - 28], [bx, by], p);
          const grow = 0.25 + p * 0.75;
          drawIsoBox(ctx, x, y, 6.2 * scale * grow, 4.4 * scale * grow, 4.4 * scale * grow, '#f0db4f', '#5fae8f', '#194d3d', 1);
        }
      } else {
        const bob = reduced ? 0 : Math.sin(time * 0.0028 + i * 0.45) * 1.5;
        drawIsoBox(ctx, bx, by + bob, 6.2 * scale, 4.4 * scale, 4.4 * scale, '#f0db4f', '#5fae8f', '#194d3d', 0.96);
      }
    }
  }

  if (!reduced) {
    if (hibernated && arrivedCount === cells) {
      const cycle = (time * 0.00042) % 1;
      if (cycle < 0.36) {
        const p = easeInOut(cycle / 0.36);
        const [x, y] = quadBezier([storeX - 8, storeY + 8], [W * 0.7, H * 0.86], [hopX, hopY], p);
        drawPacketDot(ctx, x, y, 3.3, '#7be3b0', 1);
      } else if (cycle < 0.62) {
        const p = (cycle - 0.36) / 0.26;
        const pop = Math.sin(p * Math.PI);
        drawIsoBox(ctx, hopX, hopY - pop * 12, 8.5 * (0.7 + 0.4 * pop), 6 * (0.7 + 0.4 * pop), 6 * (0.7 + 0.4 * pop), '#f0db4f', '#7be3b0', '#194d3d', 1);
      } else {
        const p = easeInOut((cycle - 0.62) / 0.38);
        const [x, y] = quadBezier([hopX, hopY], [W * 0.7, H * 0.26], [storeX - 8, storeY - 4], p);
        drawPacketDot(ctx, x, y, 3.3, '#f0db4f', 1);
        if (p > 0.9) state.storePulse = Math.min(1, state.storePulse + 0.4);
      }
    } else if (!hibernated) {
      const t1 = (time * 0.00055) % 1;
      const [x1, y1] = quadBezier([hopX, hopY], [W * 0.7, H * 0.26], [storeX - 10, storeY - 4], easeInOut(t1));
      drawPacketDot(ctx, x1, y1, 2.4, '#f0db4f', 0.85);
      const t2 = (time * 0.00055 + 0.5) % 1;
      const [x2, y2] = quadBezier([storeX - 10, storeY + 8], [W * 0.7, H * 0.86], [hopX, hopY], easeInOut(t2));
      drawPacketDot(ctx, x2, y2, 2.4, '#7be3b0', 0.85);
    }
  }

  const storedNow = hibernated ? Math.round((arrivedCount / Math.max(1, cells)) * n) : 0;
  const dbLabel = diskSubLabel !== null
    ? (storedNow > 0 ? diskSubLabel : '0 on disk')
    : null;
  drawDatabase(ctx, storeX, storeY, storedNow, state.storePulse, hibernated, dbLabel);
}

// Build standard two-pane dark exhibit shell
function buildShell(el, { title, leftName, leftCaption, rightCaption, controlsHTML }) {
  el.innerHTML = `
    <div class="compare-lab__bar">
      <div class="compare-lab__title"><strong>${title}</strong></div>
      <div class="compare-lab__controls">${controlsHTML}</div>
    </div>
    <div class="compare-lab__stage">
      <div class="compare-lab__pane compare-lab__pane--comp">
        <div class="compare-lab__pane-head">
          <span class="compare-lab__engine">${leftName}</span>
          <span class="compare-lab__metric" data-metric="left"></span>
        </div>
        <canvas class="compare-lab__canvas" data-canvas="left"></canvas>
        <p class="compare-lab__caption" data-caption="left">${leftCaption}</p>
      </div>
      <div class="compare-lab__pane compare-lab__pane--ts">
        <div class="compare-lab__pane-head">
          <span class="compare-lab__engine">tinyscript</span>
          <span class="compare-lab__metric" data-metric="right"></span>
        </div>
        <canvas class="compare-lab__canvas" data-canvas="right"></canvas>
        <p class="compare-lab__caption" data-caption="right">${rightCaption}</p>
      </div>
    </div>
  `;
  return {
    cL: el.querySelector('[data-canvas="left"]'),
    cR: el.querySelector('[data-canvas="right"]'),
    mL: el.querySelector('[data-metric="left"]'),
    mR: el.querySelector('[data-metric="right"]'),
    capL: el.querySelector('[data-caption="left"]'),
    capR: el.querySelector('[data-caption="right"]'),
  };
}

// 1. HERMES: 4 MiB aligned mmap segments + Hades concurrent GC mark/sweep scanner vs tinyscript sessions -> DATABASE
function mountHermes(el, { reduced, facts }) {
  const tsBase = facts.fact('memory.base.total');
  const tsIdle = facts.fact('memory.session.idle');
  const tsMem = facts.mem('tinyscript');
  const ui = buildShell(el, {
    title: el.dataset.title || `4 MiB mmap segments & Hades GC vs ${tsIdle} idle sessions`,
    leftName: 'Hermes',
    leftCaption: '4 MiB aligned mmap segments (YG + Old Gen) scanned concurrently by a background Hades GC thread.',
    rightCaption: `One ${tsBase} shared base serves every session at ${tsIdle} idle; idle sessions serialize into your database.`,
    controlsHTML: `
      <label class="compare-lab__slider-wrap">
        <span>Sessions</span>
        <input class="compare-lab__slider" type="range" min="0" max="100" value="67" aria-label="Number of isolated sessions">
        <span class="compare-lab__count">479</span>
      </label>
      <button class="compare-lab__toggle" type="button" aria-pressed="false">Hibernate idle</button>
    `,
  });
  const slider = el.querySelector('.compare-lab__slider');
  const countEl = el.querySelector('.compare-lab__count');
  const hibBtn = el.querySelector('.compare-lab__toggle');
  const state = { n: 479, hibernated: false, transitionStart: -10000, storePulse: 0 };

  const sync = () => {
    state.n = Math.max(1, Math.min(10000, Math.round(Math.pow(10, (Number(slider.value) / 100) * 4))));
    countEl.textContent = state.n.toLocaleString();
    ui.mL.textContent = fmtBytes(state.n * 4096);
    ui.mR.textContent = state.hibernated ? `${tsBase} (+ 0 B idle)` : fmtBytes(tsMem.baseKiB + state.n * tsMem.idleKiB);
    ui.capR.textContent = state.hibernated
      ? 'Idle sessions serialize out of RAM into your database (0 engine bytes left in memory) and wake back on the next request.'
      : `One ${tsBase} shared base serves ${state.n.toLocaleString()} isolated sessions at ${tsIdle} idle each, flushing state to your database when idle.`;
  };
  slider.addEventListener('input', sync);
  hibBtn.addEventListener('click', () => {
    state.hibernated = !state.hibernated;
    state.transitionStart = performance.now();
    hibBtn.setAttribute('aria-pressed', String(state.hibernated));
    hibBtn.textContent = state.hibernated ? 'Wake sessions' : 'Hibernate idle';
    sync();
  });
  sync();

  const frame = (time) => {
    // Left canvas: 4 MiB aligned mmap segments with explicit boundary addresses + YG/OG + Hades concurrent GC scan beam
    const { ctx, W, H } = prepCanvas(ui.cL);
    drawGrid(ctx, W, H);

    const segCount = Math.min(12, Math.max(2, Math.round(Math.log2(state.n + 1) * 1.1)));
    const cols = segCount > 6 ? 3 : 2;
    const scanPhase = reduced ? 0.5 : (time * 0.00055) % 1;
    const scanX = 34 + scanPhase * (W - 68);

    // Draw 4 MiB aligned mmap address rails
    ctx.strokeStyle = 'rgba(123, 227, 176, 0.14)';
    ctx.setLineDash([3, 4]);
    for (let c = 0; c < cols; c++) {
      const rx = W * 0.5 + (c - (cols - 1) / 2) * 102;
      ctx.beginPath(); ctx.moveTo(rx, 24); ctx.lineTo(rx, H - 22); ctx.stroke();
    }
    ctx.setLineDash([]);

    // Draw 4 MiB segments (top slab = Young Gen, lower slabs = Old Gen)
    for (let i = 0; i < segCount; i++) {
      const col = i % cols;
      const layer = Math.floor(i / cols);
      const cx = W * 0.5 + (col - (cols - 1) / 2) * 102;
      const cy = H * 0.76 - layer * 22;
      const isYG = layer === Math.floor((segCount - 1) / cols) && col === 0;
      const distToScan = Math.abs(cx - scanX);
      const scanned = !isYG && distToScan < 38;

      const topC = isYG ? '#7be3b0' : scanned ? '#4be099' : '#2bb673';
      const leftC = isYG ? '#38b577' : scanned ? '#249e62' : '#1b7a4b';
      const rightC = isYG ? '#238253' : scanned ? '#186e43' : '#125433';
      drawIsoBox(ctx, cx, cy, 38, 22, 13, topC, leftC, rightC);

      // Tiny allocation mark dots inside each 4 MiB segment
      if (scanned) {
        drawPacketDot(ctx, cx - 10, cy - 8, 1.8, '#fff9d6', 0.9);
        drawPacketDot(ctx, cx + 12, cy - 5, 1.8, '#7be3b0', 0.9);
      }
      if (layer === 0) {
        ctx.fillStyle = 'rgba(203, 187, 162, 0.72)';
        ctx.font = '600 9px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText(`4 MiB mmap`, cx, cy + 32);
      }
    }

    // Hades concurrent GC background sweep beam
    const beamGrad = ctx.createLinearGradient(scanX - 28, 0, scanX + 28, 0);
    beamGrad.addColorStop(0, 'rgba(123, 227, 176, 0)');
    beamGrad.addColorStop(0.5, 'rgba(123, 227, 176, 0.24)');
    beamGrad.addColorStop(1, 'rgba(123, 227, 176, 0)');
    ctx.fillStyle = beamGrad;
    ctx.fillRect(scanX - 28, 18, 56, H - 36);
    ctx.strokeStyle = 'rgba(123, 227, 176, 0.75)';
    ctx.lineWidth = 1.5;
    ctx.beginPath(); ctx.moveTo(scanX, 18); ctx.lineTo(scanX, H - 18); ctx.stroke();

    ctx.fillStyle = '#7be3b0';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('HADES CONCURRENT MARK/SWEEP', 14, 16);

    // Right canvas: tinyscript shared base + idle sessions hopping to DATABASE
    const r = prepCanvas(ui.cR);
    drawGrid(r.ctx, r.W, r.H);
    drawTinyscriptRealms(r.ctx, r.W, r.H, state, time, reduced, tsBase);

    if (!reduced) requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}

// 1b. IBEX CROSSOVER: Real measured cold-start + warm-call total time chart
// 100% XML-driven from data/cold-boot-ibex.xml and data/real-libraries-ibex.xml via data-exhibit-facts.
function mountIbexCrossover(el, { facts }) {
  const bench = facts.ibexBench();
  const coldTs = bench.coldBoot.tsTsbMs;
  const coldIbex = bench.coldBoot.ibexStandaloneMs;
  const featured = ['zod', 'react', 'xstate', 'valibot', 'yaml']
    .map((id) => bench.libs.find((l) => l.id === id))
    .filter(Boolean);
  const libs = featured.length ? featured : bench.libs.slice(0, 5);
  const maxCalls = 40;
  const state = { libID: libs[0].id, calls: 5 };

  const title = el.dataset.title || 'Warm calls vs cold start: where Ibex passes tinyscript';
  el.innerHTML = `
    <div class="compare-lab__bar">
      <div class="compare-lab__title"><strong>${title}</strong></div>
      <div class="ta-seg compare-lab__presets" role="group" aria-label="Benchmarked npm library">
        ${libs.map((l) => `<button type="button" class="compare-lab__preset" data-lib="${l.id}" aria-pressed="${l.id === state.libID ? 'true' : 'false'}">${l.label}</button>`).join('')}
      </div>
    </div>
    <div class="compare-lab__controls-row">
      <label class="compare-lab__slider-wrap">
        <span>Calls per invocation</span>
        <input class="compare-lab__slider" type="range" min="1" max="${maxCalls}" value="${state.calls}" aria-label="Number of warm calls per invocation">
        <span class="compare-lab__count">${state.calls}</span>
      </label>
      <span class="compare-lab__crossover-note" data-xover-note></span>
    </div>
    <div class="compare-lab__summary-strip">
      <div class="compare-lab__stat compare-lab__stat--ts">
        <span class="compare-lab__stat-lbl">tinyscript (.tsb)</span>
        <strong class="compare-lab__stat-val" data-val="ts"></strong>
        <span class="compare-lab__stat-sub" data-sub="ts"></span>
      </div>
      <div class="compare-lab__stat">
        <span class="compare-lab__stat-lbl" style="color:#a8adff">Ibex (standalone .ibc)</span>
        <strong class="compare-lab__stat-val" data-val="ibex"></strong>
        <span class="compare-lab__stat-sub" data-sub="ibex"></span>
      </div>
      <div class="compare-lab__stat">
        <span class="compare-lab__stat-lbl">Faster for this run</span>
        <strong class="compare-lab__stat-val" data-val="winner"></strong>
        <span class="compare-lab__stat-sub" data-sub="winner"></span>
      </div>
    </div>
    <div class="compare-lab__chart-wrap">
      <canvas class="compare-lab__canvas compare-lab__canvas--tall" aria-label="Line chart of total wall-clock time vs calls per invocation for tinyscript and Ibex"></canvas>
    </div>
    <p class="compare-lab__foot-note">
      Total time = measured cold CLI startup (${coldTs.toFixed(2)} ms tinyscript .tsb vs ${coldIbex.toFixed(2)} ms Ibex .ibc) + N × warm library call. Long-lived servers pay startup once, so Ibex leads on warm compute immediately.
    </p>
  `;

  const canvas = el.querySelector('canvas');
  const slider = el.querySelector('.compare-lab__slider');
  const countEl = el.querySelector('.compare-lab__count');
  const noteEl = el.querySelector('[data-xover-note]');
  const valTs = el.querySelector('[data-val="ts"]');
  const subTs = el.querySelector('[data-sub="ts"]');
  const valIbex = el.querySelector('[data-val="ibex"]');
  const subIbex = el.querySelector('[data-sub="ibex"]');
  const valWin = el.querySelector('[data-val="winner"]');
  const subWin = el.querySelector('[data-sub="winner"]');
  const libBtns = [...el.querySelectorAll('[data-lib]')];

  const curLib = () => libs.find((l) => l.id === state.libID) || libs[0];

  const draw = () => {
    const lib = curLib();
    const n = state.calls;
    const tsTotal = coldTs + n * lib.tsMs;
    const ibexTotal = coldIbex + n * lib.ibexMs;
    const deltaPerCall = lib.tsMs - lib.ibexMs;
    const xover = deltaPerCall > 0.001 ? (coldIbex - coldTs) / deltaPerCall : null;

    countEl.textContent = String(n);
    valTs.textContent = `${tsTotal.toFixed(1)} ms`;
    subTs.textContent = `${coldTs.toFixed(2)} ms boot + ${n} × ${lib.tsMs.toFixed(2)} ms`;
    valIbex.textContent = `${ibexTotal.toFixed(1)} ms`;
    subIbex.textContent = `${coldIbex.toFixed(2)} ms boot + ${n} × ${lib.ibexMs.toFixed(2)} ms`;

    if (tsTotal < ibexTotal) {
      valWin.textContent = `tinyscript (${(ibexTotal / tsTotal).toFixed(2)}×)`;
      valWin.style.color = '#7be3b0';
    } else {
      valWin.textContent = `Ibex (${(tsTotal / ibexTotal).toFixed(2)}×)`;
      valWin.style.color = '#a8adff';
    }
    if (xover && xover > 0) {
      const xCeil = Math.ceil(xover);
      noteEl.textContent = `Crossover: ~${xCeil} call${xCeil === 1 ? '' : 's'} on ${lib.label}`;
      subWin.textContent = xCeil <= 1 ? 'Ibex leads from call 1' : `Ibex overtakes tinyscript at call ${xCeil}`;
    } else {
      noteEl.textContent = 'tinyscript leads across range';
      subWin.textContent = 'Faster cold start dominates';
    }

    const { ctx, W, H } = prepCanvas(canvas);
    const padL = 56;
    const padR = 24;
    const padT = 22;
    const padB = 34;
    const plotW = Math.max(120, W - padL - padR);
    const plotH = Math.max(100, H - padT - padB);

    const maxYRaw = Math.max(coldTs + maxCalls * lib.tsMs, coldIbex + maxCalls * lib.ibexMs);
    const stepChoices = [5, 10, 20, 50, 100, 200, 500, 1000];
    const yStep = stepChoices.find((s) => maxYRaw / s <= 5) || 500;
    const maxY = Math.ceil(maxYRaw / yStep) * yStep;

    const toX = (c) => padL + ((c - 1) / (maxCalls - 1)) * plotW;
    const toY = (ms) => padT + plotH - (ms / maxY) * plotH;

    // Subtle shaded advantage regions left/right of crossover
    if (xover && xover > 1 && xover < maxCalls) {
      const xPx = toX(xover);
      ctx.fillStyle = 'rgba(240, 219, 79, 0.045)';
      ctx.fillRect(padL, padT, xPx - padL, plotH);
      ctx.fillStyle = 'rgba(110, 116, 245, 0.06)';
      ctx.fillRect(xPx, padT, padL + plotW - xPx, plotH);
    } else if (xover && xover <= 1) {
      ctx.fillStyle = 'rgba(110, 116, 245, 0.05)';
      ctx.fillRect(padL, padT, plotW, plotH);
    }

    // Horizontal grid & Y ticks
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.08)';
    ctx.lineWidth = 1;
    ctx.font = '600 10px ui-monospace, monospace';
    ctx.fillStyle = '#a99b88';
    ctx.textAlign = 'right';
    for (let yv = 0; yv <= maxY; yv += yStep) {
      const y = toY(yv);
      ctx.beginPath();
      ctx.moveTo(padL, y);
      ctx.lineTo(padL + plotW, y);
      ctx.stroke();
      ctx.fillText(`${yv} ms`, padL - 8, y + 3.5);
    }

    // Vertical X ticks
    ctx.textAlign = 'center';
    [1, 10, 20, 30, 40].forEach((cv) => {
      const x = toX(cv);
      ctx.strokeStyle = 'rgba(241, 230, 210, 0.06)';
      ctx.beginPath();
      ctx.moveTo(x, padT);
      ctx.lineTo(x, padT + plotH);
      ctx.stroke();
      ctx.fillStyle = '#a99b88';
      ctx.fillText(cv === 1 ? '1 call' : String(cv), x, padT + plotH + 18);
    });

    // Axes
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.22)';
    ctx.beginPath();
    ctx.moveTo(padL, padT);
    ctx.lineTo(padL, padT + plotH);
    ctx.lineTo(padL + plotW, padT + plotH);
    ctx.stroke();

    // Crossover vertical dashed rule
    if (xover && xover >= 1 && xover <= maxCalls) {
      const xPx = toX(xover);
      const yPx = toY(coldTs + xover * lib.tsMs);
      ctx.strokeStyle = 'rgba(241, 230, 210, 0.42)';
      ctx.setLineDash([4, 4]);
      ctx.beginPath();
      ctx.moveTo(xPx, padT);
      ctx.lineTo(xPx, padT + plotH);
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.fillStyle = '#f1e6d2';
      ctx.font = '700 9.5px ui-monospace, monospace';
      ctx.textAlign = xPx > padL + plotW * 0.7 ? 'right' : 'left';
      ctx.fillText(`crossover ~${Math.ceil(xover)} calls`, xPx + (xPx > padL + plotW * 0.7 ? -6 : 6), padT + 12);
      ctx.fillStyle = '#faf6ee';
      ctx.beginPath();
      ctx.arc(xPx, yPx, 3.5, 0, Math.PI * 2);
      ctx.fill();
    }

    // Plot curves
    const plotLine = (cold, warm, color) => {
      ctx.strokeStyle = color;
      ctx.lineWidth = 2.4;
      ctx.beginPath();
      ctx.moveTo(toX(1), toY(cold + warm));
      ctx.lineTo(toX(maxCalls), toY(cold + maxCalls * warm));
      ctx.stroke();
    };
    plotLine(coldTs, lib.tsMs, '#f0db4f');
    plotLine(coldIbex, lib.ibexMs, '#8d93ff');

    // End-of-line labels
    const tsEndY = toY(coldTs + maxCalls * lib.tsMs);
    const ibexEndY = toY(coldIbex + maxCalls * lib.ibexMs);
    const tooClose = Math.abs(tsEndY - ibexEndY) < 16;
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'right';
    ctx.fillStyle = '#f0db4f';
    ctx.fillText('tinyscript', padL + plotW - 6, Math.max(padT + 11, tsEndY - (tooClose ? 10 : 7)));
    ctx.fillStyle = '#a8adff';
    ctx.fillText('Ibex', padL + plotW - 6, Math.min(padT + plotH - 6, ibexEndY + (tooClose ? 13 : 12)));

    // Selected call count cursor
    const cx = toX(n);
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.28)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(cx, padT);
    ctx.lineTo(cx, padT + plotH);
    ctx.stroke();
    drawPacketDot(ctx, cx, toY(tsTotal), 3.4, '#f0db4f', 1);
    drawPacketDot(ctx, cx, toY(ibexTotal), 3.4, '#8d93ff', 1);
  };

  slider.addEventListener('input', () => {
    state.calls = Number(slider.value);
    draw();
  });
  libBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.libID = btn.dataset.lib;
      libBtns.forEach((b) => b.setAttribute('aria-pressed', String(b === btn)));
      draw();
    });
  });
  window.addEventListener('resize', draw);
  draw();
}

// 1c. IBEX MEMORY: Real measured physical RAM scaling chart vs 8 GB host ceiling
// 100% XML-driven for both tinyscript (sessionMemory + roundRobin) and Ibex (data/session-memory-ibex.xml + data/round-robin-ibex.xml).
function mountIbexMemory(el, { facts }) {
  const tsMem = facts.mem('tinyscript');
  const tsRR = facts.rr('tinyscript');
  const ibexData = facts.ibexBench();
  const ibexMem = ibexData.memory;
  const tsBaseLabel = facts.fact('memory.base.total');
  const tsIdleLabel = facts.fact('memory.session.idle');
  const tsActiveLabel = facts.fact('round-robin.tinyscript.bytes');
  const hostRamGB = ibexData.hostRamGB;
  const hostRamKiB = hostRamGB * 1024 * 1024;
  const ibexIdleKiB = ibexMem.idleKiB;
  const ibexActiveKiB = ibexMem.rrBytesPerInstance / 1024;
  const poolWorkers = 8;

  const state = { mode: 'idle', exp: 4.5 }; // ~31,623 sessions (right around the 8 GB ceiling)
  const title = el.dataset.title || 'Measured session RAM: Ibex vs tinyscript';
  el.innerHTML = `
    <div class="compare-lab__bar">
      <div class="compare-lab__title"><strong>${title}</strong></div>
      <div class="ta-seg compare-lab__presets compare-lab__presets--3" role="group" aria-label="Memory workload mode">
        <button type="button" class="compare-lab__preset" data-mode="idle" aria-pressed="true">Idle realms</button>
        <button type="button" class="compare-lab__preset" data-mode="active" aria-pressed="false">Active stateful</button>
        <button type="button" class="compare-lab__preset" data-mode="pool" aria-pressed="false">AgentPool (${poolWorkers})</button>
      </div>
    </div>
    <div class="compare-lab__controls-row">
      <label class="compare-lab__slider-wrap">
        <span>Concurrent sessions</span>
        <input class="compare-lab__slider" type="range" min="100" max="600" value="450" aria-label="Concurrent isolated sessions (log scale)">
        <span class="compare-lab__count">31,623</span>
      </label>
      <span class="compare-lab__crossover-note" data-ceiling-note></span>
    </div>
    <div class="compare-lab__summary-strip">
      <div class="compare-lab__stat">
        <span class="compare-lab__stat-lbl" style="color:#a8adff" data-lbl="ibex">Ibex (measured RSS)</span>
        <strong class="compare-lab__stat-val" data-val="ibex"></strong>
        <span class="compare-lab__stat-sub" data-sub="ibex"></span>
      </div>
      <div class="compare-lab__stat compare-lab__stat--ts">
        <span class="compare-lab__stat-lbl" data-lbl="ts">tinyscript (measured)</span>
        <strong class="compare-lab__stat-val" data-val="ts"></strong>
        <span class="compare-lab__stat-sub" data-sub="ts"></span>
      </div>
      <div class="compare-lab__stat">
        <span class="compare-lab__stat-lbl">On an ${hostRamGB} GB host</span>
        <strong class="compare-lab__stat-val" data-val="fit"></strong>
        <span class="compare-lab__stat-sub" data-sub="fit"></span>
      </div>
    </div>
    <div class="compare-lab__chart-wrap">
      <canvas class="compare-lab__canvas compare-lab__canvas--tall" aria-label="Log-log chart of measured physical RAM for concurrent isolated sessions in Ibex and tinyscript against an 8 GB host ceiling"></canvas>
    </div>
    <p class="compare-lab__foot-note" data-foot-note></p>
  `;

  const canvas = el.querySelector('canvas');
  const slider = el.querySelector('.compare-lab__slider');
  const countEl = el.querySelector('.compare-lab__count');
  const ceilEl = el.querySelector('[data-ceiling-note]');
  const lblIbex = el.querySelector('[data-lbl="ibex"]');
  const valIbex = el.querySelector('[data-val="ibex"]');
  const subIbex = el.querySelector('[data-sub="ibex"]');
  const valTs = el.querySelector('[data-val="ts"]');
  const subTs = el.querySelector('[data-sub="ts"]');
  const valFit = el.querySelector('[data-val="fit"]');
  const subFit = el.querySelector('[data-sub="fit"]');
  const footEl = el.querySelector('[data-foot-note]');
  const modeBtns = [...el.querySelectorAll('[data-mode]')];

  const fmtMem = (kib) => {
    if (kib < 1024) return `${Math.round(kib)} KiB`;
    if (kib < 1024 * 1024) return `${(kib / 1024).toFixed(kib < 10240 ? 1 : 0)} MiB`;
    if (kib < 1024 * 1024 * 1024) return `${(kib / (1024 * 1024)).toFixed(1)} GiB`;
    return `${(kib / (1024 * 1024 * 1024)).toFixed(2)} TiB`;
  };

  const tsKiBFor = (n) => (state.mode === 'active'
    ? (tsRR.baseBytes + n * tsRR.bytesPerInstance) / 1024
    : tsMem.baseKiB + n * tsMem.idleKiB);

  const ibexPerVMKiB = () => (state.mode === 'active' ? ibexActiveKiB : ibexIdleKiB);
  const ibexKiBFor = (n) => (state.mode === 'pool' ? poolWorkers * ibexIdleKiB : n * ibexPerVMKiB());

  const draw = () => {
    const n = Math.round(Math.pow(10, state.exp));
    const tsKiB = tsKiBFor(n);
    const ibexKiB = ibexKiBFor(n);
    const perVMKiB = ibexPerVMKiB();
    const maxIbexInHost = Math.floor(hostRamKiB / perVMKiB);
    countEl.textContent = n.toLocaleString();

    if (state.mode === 'pool') {
      lblIbex.textContent = `Ibex AgentPool (${poolWorkers} workers)`;
      valIbex.textContent = fmtMem(ibexKiB);
      subIbex.textContent = `${poolWorkers} × ${Math.round(ibexIdleKiB)} KiB RSS · ~25 µs reset`;
      valTs.textContent = fmtMem(tsKiB);
      subTs.textContent = `${tsBaseLabel} base + ${tsIdleLabel}/realm live`;
      valFit.textContent = `${poolWorkers} live · ${(n - poolWorkers > 0 ? (n - poolWorkers).toLocaleString() : '0')} queued`;
      valFit.style.color = '#a8adff';
      subFit.textContent = 'tinyscript keeps all live; Ibex reuses workers';
      ceilEl.textContent = `Pool caps RSS at ${fmtMem(ibexKiB)} (${poolWorkers} concurrent VMs)`;
      footEl.textContent = `Instead of holding every session in RAM, an Ibex AgentPool reuses ${poolWorkers} worker VMs (~${fmtMem(ibexKiB)} RSS) and resets each between requests in ~25 µs. tinyscript keeps all ${n.toLocaleString()} isolated realms live in ${fmtMem(tsKiB)} (or 0 B RAM hibernated).`;
    } else {
      const ratio = ibexKiB / tsKiB;
      lblIbex.textContent = 'Ibex (measured RSS)';
      valIbex.textContent = fmtMem(ibexKiB);
      subIbex.textContent = state.mode === 'active'
        ? `${Math.round(ibexActiveKiB)} KiB/VM measured at 1,000 VMs`
        : `${Math.round(ibexIdleKiB)} KiB/VM measured after major GC`;
      valTs.textContent = fmtMem(tsKiB);
      subTs.textContent = state.mode === 'active'
        ? `${tsActiveLabel}/session measured at 1M`
        : `${tsBaseLabel} base + ${tsIdleLabel}/realm`;
      const ibexFits = ibexKiB <= hostRamKiB;
      valFit.textContent = `${Math.round(ratio).toLocaleString()}× less RAM`;
      valFit.style.color = '#7be3b0';
      subFit.textContent = ibexFits
        ? `Both fit · Ibex hits ${hostRamGB} GB at ~${maxIbexInHost.toLocaleString()} VMs`
        : `Ibex exceeds ${hostRamGB} GB (~${maxIbexInHost.toLocaleString()} VMs max)`;
      ceilEl.textContent = `Ibex hits ${hostRamGB} GB at ~${maxIbexInHost.toLocaleString()} VMs`;
      footEl.textContent = state.mode === 'active'
        ? `Log-log scale. Physical RAM measured on Linux with identical stateful order sessions and checksums: Ibex faults ${Math.round(ibexActiveKiB)} KiB/VM across 1,000 live VMs (${ibexMem.rrUsPerEvent.toFixed(2)} µs/tick), tinyscript uses ${tsActiveLabel}/session across 1,000,000 live sessions.`
        : `Log-log scale. Physical RAM measured on Linux with identical idle sessions: Ibex's demand-paged heap cage (4 MiB minimum virtual heap) faults ${Math.round(ibexIdleKiB)} KiB/VM after major GC; tinyscript shares one ${tsBaseLabel} base and uses ${tsIdleLabel}/realm (0 B hibernated).`;
    }

    const { ctx, W, H } = prepCanvas(canvas);
    const padL = 62;
    const padR = 24;
    const padT = 22;
    const padB = 34;
    const plotW = Math.max(120, W - padL - padR);
    const plotH = Math.max(100, H - padT - padB);

    const minExpX = 1; // 10
    const maxExpX = 6; // 1,000,000
    const minExpY = 2.6; // ~400 KiB
    const maxExpY = 8.8; // ~630 GiB in KiB

    const toX = (expX) => padL + ((expX - minExpX) / (maxExpX - minExpX)) * plotW;
    const toY = (kib) => {
      const e = Math.log10(Math.max(400, kib));
      return padT + plotH - ((e - minExpY) / (maxExpY - minExpY)) * plotH;
    };

    const yTicks = [
      { kib: 1024, label: '1 MiB' },
      { kib: 10 * 1024, label: '10 MiB' },
      { kib: 100 * 1024, label: '100 MiB' },
      { kib: 1024 * 1024, label: '1 GiB' },
      { kib: 10 * 1024 * 1024, label: '10 GiB' },
      { kib: 100 * 1024 * 1024, label: '100 GiB' },
    ];
    ctx.font = '600 10px ui-monospace, monospace';
    ctx.textAlign = 'right';
    yTicks.forEach((tk) => {
      const y = toY(tk.kib);
      if (y >= padT && y <= padT + plotH) {
        ctx.strokeStyle = 'rgba(241, 230, 210, 0.08)';
        ctx.lineWidth = 1;
        ctx.beginPath();
        ctx.moveTo(padL, y);
        ctx.lineTo(padL + plotW, y);
        ctx.stroke();
        ctx.fillStyle = '#a99b88';
        ctx.fillText(tk.label, padL - 8, y + 3.5);
      }
    });

    const xTicks = [
      { e: 1, label: '10' },
      { e: 2, label: '100' },
      { e: 3, label: '1k' },
      { e: 4, label: '10k' },
      { e: 5, label: '100k' },
      { e: 6, label: '1M' },
    ];
    ctx.textAlign = 'center';
    xTicks.forEach((tk) => {
      const x = toX(tk.e);
      ctx.strokeStyle = 'rgba(241, 230, 210, 0.06)';
      ctx.beginPath();
      ctx.moveTo(x, padT);
      ctx.lineTo(x, padT + plotH);
      ctx.stroke();
      ctx.fillStyle = '#a99b88';
      ctx.fillText(tk.label, x, padT + plotH + 18);
    });

    // 8 GB host RAM ceiling line
    const ceilY = toY(hostRamKiB);
    ctx.fillStyle = 'rgba(232, 108, 108, 0.06)';
    ctx.fillRect(padL, padT, plotW, Math.max(0, ceilY - padT));
    ctx.strokeStyle = 'rgba(255, 130, 130, 0.65)';
    ctx.lineWidth = 1.25;
    ctx.setLineDash([5, 4]);
    ctx.beginPath();
    ctx.moveTo(padL, ceilY);
    ctx.lineTo(padL + plotW, ceilY);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = '#ff9494';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'right';
    ctx.fillText(`${hostRamGB} GB host RAM ceiling`, padL + plotW - 6, ceilY - 6);

    // Axes
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.22)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(padL, padT);
    ctx.lineTo(padL, padT + plotH);
    ctx.lineTo(padL + plotW, padT + plotH);
    ctx.stroke();

    const drawCurve = (fn, color, dashed = false, width = 2.4) => {
      ctx.save();
      ctx.strokeStyle = color;
      ctx.lineWidth = width;
      if (dashed) ctx.setLineDash([4, 4]);
      ctx.beginPath();
      const steps = 60;
      for (let i = 0; i <= steps; i++) {
        const e = minExpX + (i / steps) * (maxExpX - minExpX);
        const x = toX(e);
        const y = Math.max(padT, Math.min(padT + plotH, toY(fn(Math.pow(10, e)))));
        if (i === 0) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      }
      ctx.stroke();
      ctx.restore();
    };

    drawCurve(ibexKiBFor, '#8d93ff', false, 2.4);
    drawCurve(tsKiBFor, '#f0db4f', false, 2.4);

    if (state.mode !== 'pool') {
      const hitExp = Math.log10(maxIbexInHost);
      const hx = toX(hitExp);
      ctx.fillStyle = '#ff7b7b';
      ctx.beginPath();
      ctx.arc(hx, ceilY, 3.8, 0, Math.PI * 2);
      ctx.fill();
      ctx.fillStyle = '#ff9494';
      ctx.font = '700 9px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText(`~${Math.round(maxIbexInHost / 1000)}k VMs`, hx + 6, ceilY + 13);
    }

    // Inline curve labels near right side, placed cleanly clear of the lines
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'right';
    const ibexEndY = Math.max(padT + 14, Math.min(padT + plotH - 14, toY(ibexKiBFor(1e6))));
    const tsEndY = Math.max(padT + 14, Math.min(padT + plotH - 14, toY(tsKiBFor(1e6))));
    if (state.mode === 'pool') {
      ctx.fillStyle = '#f0db4f';
      ctx.fillText('tinyscript (idle)', padL + plotW - 6, tsEndY - 10);
      ctx.fillStyle = '#a8adff';
      ctx.fillText(`AgentPool (${poolWorkers})`, padL + plotW - 6, ibexEndY + 14);
    } else {
      ctx.fillStyle = '#a8adff';
      ctx.fillText('Ibex (measured RSS)', padL + plotW - 6, ibexEndY + 15);
      ctx.fillStyle = '#f0db4f';
      ctx.fillText(state.mode === 'active' ? 'tinyscript (active)' : 'tinyscript (idle)', padL + plotW - 6, tsEndY + 15);
    }

    // Current slider cursor
    const cx = toX(state.exp);
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.28)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(cx, padT);
    ctx.lineTo(cx, padT + plotH);
    ctx.stroke();
    drawPacketDot(ctx, cx, Math.max(padT, toY(ibexKiB)), 3.4, '#8d93ff', 1);
    drawPacketDot(ctx, cx, Math.max(padT, toY(tsKiB)), 3.4, '#f0db4f', 1);
  };

  slider.addEventListener('input', () => {
    state.exp = Number(slider.value) / 100;
    draw();
  });
  modeBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.mode = btn.dataset.mode;
      modeBtns.forEach((b) => b.setAttribute('aria-pressed', String(b === btn)));
      draw();
    });
  });
  window.addEventListener('resize', draw);
  draw();
}

// 2. V8 ISOLATES: Isolate floor & multi-tier JIT warmup vs zero-JIT tinyscript sessions
function mountIsolates(el, { reduced, facts }) {
  const tsBase = facts.fact('memory.base.total');
  const tsIdle = facts.fact('memory.session.idle');
  const tsMem = facts.mem('tinyscript');
  const isoMem = facts.mem('isolates');
  const isoFloor = fmtBytes(isoMem.idleKiB);
  const ui = buildShell(el, {
    title: el.dataset.title || `V8 isolates & JIT tiers vs zero-JIT ${tsIdle} idle sessions`,
    leftName: 'V8 isolates',
    leftCaption: 'Each isolate carries its own heap and JIT compiler tiers (Ignition → Sparkplug → Maglev → TurboFan).',
    rightCaption: `One ${tsBase} shared base starts immediately with zero JIT warmup and ${tsIdle} per idle session.`,
    controlsHTML: `
      <label class="compare-lab__slider-wrap">
        <span>Sessions</span>
        <input class="compare-lab__slider" type="range" min="0" max="100" value="55" aria-label="Number of isolated sessions">
        <span class="compare-lab__count">158</span>
      </label>
      <button class="compare-lab__toggle" type="button" aria-pressed="false">Hibernate idle</button>
    `,
  });
  const slider = el.querySelector('.compare-lab__slider');
  const countEl = el.querySelector('.compare-lab__count');
  const hibBtn = el.querySelector('.compare-lab__toggle');
  const state = { n: 158, hibernated: false, transitionStart: -10000, storePulse: 0 };
  const sync = () => {
    state.n = Math.max(1, Math.min(10000, Math.round(Math.pow(10, (Number(slider.value) / 100) * 4))));
    countEl.textContent = state.n.toLocaleString();
    ui.mL.textContent = fmtBytes(state.n * isoMem.idleKiB);
    ui.mR.textContent = state.hibernated ? `${tsBase} (+ 0 B idle)` : fmtBytes(tsMem.baseKiB + state.n * tsMem.idleKiB);
  };
  slider.addEventListener('input', sync);
  hibBtn.addEventListener('click', () => {
    state.hibernated = !state.hibernated;
    state.transitionStart = performance.now();
    hibBtn.setAttribute('aria-pressed', String(state.hibernated));
    hibBtn.textContent = state.hibernated ? 'Wake sessions' : 'Hibernate idle';
    sync();
  });
  sync();

  const tiers = ['Ignition', 'Sparkplug', 'Maglev', 'TurboFan'];
  const frame = (time) => {
    const { ctx, W, H } = prepCanvas(ui.cL);
    drawGrid(ctx, W, H);
    const activeTier = reduced ? 2 : Math.floor((time * 0.0007) % 4);
    for (let i = 0; i < 4; i++) {
      const bx = W * 0.19 + i * (W * 0.21);
      const bh = 16 + i * 14;
      const lit = i <= activeTier;
      drawIsoBox(ctx, bx, H * 0.68, 24, 14, bh, lit ? '#6ea6ff' : '#2a3548', lit ? '#3d74d6' : '#1e2636', lit ? '#2953a3' : '#151b26');
      ctx.fillStyle = lit ? '#a8cbff' : '#7d8a9e';
      ctx.font = '600 9.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(tiers[i], bx, H * 0.68 + 28);
    }
    ctx.fillStyle = '#8bb8ff';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(`~${isoFloor} FLOOR + JIT TIER-UP`, 14, 16);

    const r = prepCanvas(ui.cR);
    drawGrid(r.ctx, r.W, r.H);
    drawTinyscriptRealms(r.ctx, r.W, r.H, state, time, reduced, tsBase);
    if (!reduced) requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}

// 2b. DJS: Active heap memory evolution & crossover chart (100% XML-driven)
// Shows Spawn -> Mutate heap -> Peak active RAM -> Offload idle across real
// measured workloads from examples/session-memory/results.xml, including the
// honest crossover where djs uses less RAM on few large-heap sessions.
function mountDjsActiveMemory(el, { reduced, facts }) {
  const tsMem = facts.mem('tinyscript');
  const djsMem = facts.mem('djs');
  const run5m10Ts = tsMem.runs && tsMem.runs['5mb-10'];
  const run5m10Djs = djsMem.runs && djsMem.runs['5mb-10'];
  const run5m100Ts = tsMem.runs && tsMem.runs['5mb-100'];
  const run5m100Djs = djsMem.runs && djsMem.runs['5mb-100'];
  const runIdleTs = tsMem.runs && tsMem.runs['idle-100'];
  const runIdleDjs = djsMem.runs && djsMem.runs['idle-100'];
  if (!run5m10Ts || !run5m10Djs || !run5m100Ts || !run5m100Djs || !runIdleTs || !runIdleDjs) {
    throw new Error('Missing measured runs (idle-100, 5mb-100, 5mb-10) in data-exhibit-facts');
  }

  const fmtKiB = (kib) => {
    if (kib <= 0) return '0 B';
    if (kib < 1) return `${Math.round(kib * 1024)} B`;
    if (kib < 1024) return `${Math.round(kib)} KiB`;
    if (kib < 1024 * 1024) return `${(kib / 1024).toFixed(kib < 102400 ? 1 : 0)} MiB`;
    return `${(kib / (1024 * 1024)).toFixed(2)} GiB`;
  };

  // Crossover active JSON per session only exists when tinyscript has a higher
  // per-byte heap multiplier than djs; when tinyscript is lower on both idle
  // overhead and active multiplier, tinyscript leads at every payload size.
  const hasCrossover = tsMem.heapMultiplier > djsMem.heapMultiplier;
  const crossoverKiB = hasCrossover
    ? Math.round((djsMem.idleKiB - tsMem.idleKiB) / (tsMem.heapMultiplier - djsMem.heapMultiplier))
    : null;

  const presets = [
    {
      id: '5mb-10',
      label: `${run5m10Ts.sessions} × ${Math.round(run5m10Ts.logicalBytes / run5m10Ts.sessions / 1024)} KiB`,
      sessions: run5m10Ts.sessions,
      dataKiB: Math.round(run5m10Ts.logicalBytes / run5m10Ts.sessions / 1024),
      measured: true,
      tsPeakKiB: (run5m10Ts.baseBytes + run5m10Ts.liveBytes) / 1024,
      djsPeakKiB: (run5m10Djs.baseBytes + run5m10Djs.liveBytes) / 1024,
      tsOffloadRawKiB: run5m10Ts.offloadRawBytes / 1024,
      djsOffloadRawKiB: run5m10Djs.offloadRawBytes / 1024,
      tsOffloadDiskKiB: run5m10Ts.offloadGzBytes / 1024,
      djsOffloadDiskKiB: run5m10Djs.offloadGzBytes / 1024,
    },
    {
      id: '5mb-100',
      label: `${run5m100Ts.sessions} × ${Math.round(run5m100Ts.logicalBytes / run5m100Ts.sessions / 1024)} KiB`,
      sessions: run5m100Ts.sessions,
      dataKiB: Math.round(run5m100Ts.logicalBytes / run5m100Ts.sessions / 1024),
      measured: true,
      tsPeakKiB: (run5m100Ts.baseBytes + run5m100Ts.liveBytes) / 1024,
      djsPeakKiB: (run5m100Djs.baseBytes + run5m100Djs.liveBytes) / 1024,
      tsOffloadRawKiB: run5m100Ts.offloadRawBytes / 1024,
      djsOffloadRawKiB: run5m100Djs.offloadRawBytes / 1024,
      tsOffloadDiskKiB: run5m100Ts.offloadGzBytes / 1024,
      djsOffloadDiskKiB: run5m100Djs.offloadGzBytes / 1024,
    },
    {
      id: 'scale-1k',
      label: '1,000 × 4 KiB',
      sessions: 1000,
      dataKiB: 4,
      measured: false,
    },
    {
      id: 'idle-100',
      label: `${runIdleTs.sessions} empty`,
      sessions: runIdleTs.sessions,
      dataKiB: 0,
      measured: true,
      tsPeakKiB: (runIdleTs.baseBytes + runIdleTs.liveBytes) / 1024,
      djsPeakKiB: (runIdleDjs.baseBytes + runIdleDjs.liveBytes) / 1024,
      tsOffloadRawKiB: runIdleTs.offloadRawBytes / 1024,
      djsOffloadRawKiB: runIdleDjs.offloadRawBytes / 1024,
      tsOffloadDiskKiB: runIdleTs.offloadGzBytes / 1024,
      djsOffloadDiskKiB: runIdleDjs.offloadGzBytes / 1024,
    },
  ];

  // Default to 100 x 49 KiB (5mb-100); 10 x 481 KiB (5mb-10) is one click away.
  const state = {
    presetID: '5mb-100',
    sessions: presets[1].sessions,
    dataKiB: presets[1].dataKiB,
  };

  const title = el.dataset.title || 'Active & idle memory: djs vs tinyscript';
  const crossoverBadge = hasCrossover
    ? `Crossover ≈ ${crossoverKiB} KiB/sess`
    : 'tinyscript leads at every payload size';
  el.innerHTML = `
    <div class="compare-lab__bar">
      <div class="compare-lab__title"><strong>${title}</strong></div>
      <div class="ta-seg compare-lab__presets" role="group" aria-label="Workload presets">
        ${presets.map((p) => `
          <button type="button" class="compare-lab__preset" data-preset="${p.id}" aria-pressed="${p.id === state.presetID ? 'true' : 'false'}">${p.label}</button>
        `).join('')}
      </div>
    </div>
    <p class="compare-lab__explain">
      What is being measured: each isolated session holds a shopping order book (arrays of 7-field JS objects), updates it twice, collects garbage, then saves to disk (<a href="https://github.com/tinyactors-dev/tinyactors/blob/main/website/sites/tinyscript/examples/session-memory/workload.js" class="source-trigger" data-source-popover data-src="/examples/session-memory/workload.js" data-source-file="workload.js" data-source-note="Session memory benchmark" target="_blank" rel="noopener">workload.js</a>). The slider sets how much data each session holds.
    </p>
    <div class="compare-lab__controls-row">
      <label class="compare-lab__slider-wrap">
        <span>Sessions</span>
        <input class="compare-lab__slider" data-ctl="sessions" type="range" min="0" max="100" value="25" aria-label="Concurrent sessions">
        <span class="compare-lab__count" data-val="sessions"></span>
      </label>
      <label class="compare-lab__slider-wrap">
        <span>Order-book data / session</span>
        <input class="compare-lab__slider" data-ctl="data" type="range" min="0" max="512" step="1" value="${state.dataKiB}" aria-label="Serialized JSON size of each session's order-book state in KiB">
        <span class="compare-lab__count" data-val="data"></span>
      </label>
      <span class="compare-lab__crossover-note">${crossoverBadge}</span>
    </div>
    <div class="compare-lab__summary-strip">
      <div class="compare-lab__stat compare-lab__stat--djs">
        <span class="compare-lab__stat-lbl">djs peak RAM</span>
        <strong class="compare-lab__stat-val" data-out="djs-peak"></strong>
        <span class="compare-lab__stat-sub">${djsMem.heapMultiplier.toFixed(1)}× JSON + ${Math.round(djsMem.idleKiB)} KiB/vm</span>
      </div>
      <div class="compare-lab__stat compare-lab__stat--ts">
        <span class="compare-lab__stat-lbl">tinyscript peak RAM</span>
        <strong class="compare-lab__stat-val" data-out="ts-peak"></strong>
        <span class="compare-lab__stat-sub">${tsMem.heapMultiplier.toFixed(1)}× JSON + ${Math.round(runIdleTs.liveBytes / runIdleTs.sessions)} B/sess</span>
      </div>
      <div class="compare-lab__stat compare-lab__stat--verdict">
        <span class="compare-lab__stat-lbl">Active RAM winner</span>
        <strong class="compare-lab__stat-val" data-out="winner"></strong>
        <span class="compare-lab__stat-sub" data-out="offload-sub"></span>
      </div>
    </div>
    <div class="compare-lab__chart-wrap">
      <canvas class="compare-lab__canvas compare-lab__canvas--tall" aria-label="Active RAM evolution across spawn, mutation, peak and idle offload phases for djs and tinyscript"></canvas>
    </div>
  `;

  const sSlider = el.querySelector('[data-ctl="sessions"]');
  const dSlider = el.querySelector('[data-ctl="data"]');
  const sOut = el.querySelector('[data-val="sessions"]');
  const dOut = el.querySelector('[data-val="data"]');
  const djsPeakEl = el.querySelector('[data-out="djs-peak"]');
  const tsPeakEl = el.querySelector('[data-out="ts-peak"]');
  const winnerEl = el.querySelector('[data-out="winner"]');
  const offloadSubEl = el.querySelector('[data-out="offload-sub"]');
  const presetBtns = [...el.querySelectorAll('[data-preset]')];
  const canvas = el.querySelector('canvas');

  const sessToSlider = (n) => Math.round((Math.log10(Math.max(1, n)) / 4) * 100);
  const sliderToSess = (v) => Math.max(1, Math.min(10000, Math.round(Math.pow(10, (Number(v) / 100) * 4))));

  const computeProfile = () => {
    const matched = state.presetID ? presets.find((p) => p.id === state.presetID && p.measured) : null;
    const n = state.sessions;
    const d = state.dataKiB;

    const djsSpawn = n * djsMem.idleKiB;
    const tsSpawn = tsMem.baseKiB + n * tsMem.idleKiB;

    const djsPeak = matched ? matched.djsPeakKiB : (djsSpawn + n * d * djsMem.heapMultiplier);
    const tsPeak = matched ? matched.tsPeakKiB : (tsSpawn + n * d * tsMem.heapMultiplier);

    // Offload phase: idle sessions flush state out of RAM; tinyscript keeps only shared base
    const tsOffloadRAM = tsMem.baseKiB;
    const djsOffloadRAM = 0; // djs Run.snapshot() drops the WASM instance when offloaded
    const tsOffloadRaw = matched
      ? matched.tsOffloadRawKiB
      : (n * (tsMem.offloadRawKiB + d * tsMem.offloadRawMultiplier));
    const djsOffloadRaw = matched
      ? matched.djsOffloadRawKiB
      : (n * (djsMem.offloadRawKiB + d * djsMem.offloadRawMultiplier));
    const tsOffloadGz = matched
      ? matched.tsOffloadDiskKiB
      : (n * (tsMem.offloadGzKiB + d * tsMem.offloadGzMultiplier));
    const djsOffloadGz = matched
      ? matched.djsOffloadDiskKiB
      : (n * (djsMem.offloadGzKiB + d * djsMem.offloadGzMultiplier));

    return {
      n,
      d,
      matched,
      djsSpawn,
      tsSpawn,
      djsPeak,
      tsPeak,
      tsOffloadRAM,
      djsOffloadRAM,
      tsOffloadRaw,
      djsOffloadRaw,
      tsOffloadGz,
      djsOffloadGz,
    };
  };

  let prof = computeProfile();

  const sync = () => {
    prof = computeProfile();
    sSlider.value = String(sessToSlider(state.sessions));
    dSlider.value = String(state.dataKiB);
    sOut.textContent = state.sessions.toLocaleString();
    dOut.textContent = `${state.dataKiB} KiB`;
    presetBtns.forEach((b) => b.setAttribute('aria-pressed', String(b.dataset.preset === state.presetID)));

    djsPeakEl.textContent = fmtKiB(prof.djsPeak);
    tsPeakEl.textContent = fmtKiB(prof.tsPeak);

    if (prof.djsPeak < prof.tsPeak * 0.98) {
      const ratio = (prof.tsPeak / prof.djsPeak).toFixed(1);
      winnerEl.textContent = `djs (${ratio}× smaller)`;
      winnerEl.dataset.tone = 'djs';
    } else if (prof.tsPeak < prof.djsPeak * 0.98) {
      const ratio = (prof.djsPeak / prof.tsPeak).toFixed(prof.djsPeak / prof.tsPeak >= 10 ? 0 : 1);
      winnerEl.textContent = `tinyscript (${ratio}× smaller)`;
      winnerEl.dataset.tone = 'ts';
    } else {
      winnerEl.textContent = 'Tie (at crossover)';
      winnerEl.dataset.tone = 'tie';
    }
    offloadSubEl.textContent = `Offload raw: ${fmtKiB(prof.tsOffloadRaw)} ts · ${fmtKiB(prof.djsOffloadRaw)} djs`;
  };

  presetBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      const p = presets.find((item) => item.id === btn.dataset.preset);
      if (!p) return;
      state.presetID = p.id;
      state.sessions = p.sessions;
      state.dataKiB = p.dataKiB;
      sync();
    });
  });

  sSlider.addEventListener('input', () => {
    state.presetID = '';
    state.sessions = sliderToSess(sSlider.value);
    sync();
  });

  dSlider.addEventListener('input', () => {
    state.presetID = '';
    state.dataKiB = Number(dSlider.value);
    sync();
  });

  sync();

  // Piecewise workload curve value at normalized x in [0, 1]
  // 0.00 -> 0.18: Spawn sessions
  // 0.18 -> 0.58: Mutate live order heaps (linear/smooth ramp from Spawn to Peak)
  // 0.58 -> 0.78: Steady-state peak active RAM
  // 0.78 -> 1.00: Offload idle sessions to database
  const evalCurve = (u, spawn, peak, offload) => {
    if (u <= 0.18) {
      return spawn * easeInOut(u / 0.18);
    }
    if (u <= 0.58) {
      const k = easeInOut((u - 0.18) / 0.40);
      return spawn + (peak - spawn) * k;
    }
    if (u <= 0.78) {
      return peak;
    }
    const k = easeInOut((u - 0.78) / 0.22);
    return peak + (offload - peak) * k;
  };

  const frame = (time) => {
    const dpr = Math.min(devicePixelRatio || 1, 2);
    const W = Math.max(300, canvas.clientWidth || 720);
    const H = Math.max(240, canvas.clientHeight || 276);
    if (canvas.width !== W * dpr || canvas.height !== H * dpr) {
      canvas.width = W * dpr;
      canvas.height = H * dpr;
    }
    const ctx = canvas.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, W, H);

    const padL = 68;
    const padR = 24;
    const padT = 26;
    const padB = 38;
    const plotW = W - padL - padR;
    const plotH = H - padT - padB;
    const maxY = Math.max(prof.djsPeak, prof.tsPeak, 1024) * 1.16;

    const toX = (u) => padL + u * plotW;
    const toY = (v) => padT + plotH - (v / maxY) * plotH;

    // Horizontal Y gridlines
    ctx.font = '600 10px ui-monospace, monospace';
    ctx.textAlign = 'right';
    for (let i = 0; i <= 3; i++) {
      const val = (maxY * i) / 3;
      const y = toY(val);
      ctx.strokeStyle = i === 0 ? 'rgba(241, 230, 210, 0.22)' : 'rgba(241, 230, 210, 0.08)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(padL, y);
      ctx.lineTo(W - padR, y);
      ctx.stroke();
      ctx.fillStyle = '#9a8c7a';
      ctx.fillText(fmtKiB(val), padL - 8, y + 3.5);
    }

    // Phase markers
    const phases = [
      { u: 0.09, end: 0.18, label: '1. SPAWN EMPTY' },
      { u: 0.38, end: 0.58, label: '2. LOAD & MUTATE' },
      { u: 0.68, end: 0.78, label: '3. STEADY RAM (GC)' },
      { u: 0.89, end: 1.0, label: '4. OFFLOAD TO DISK' },
    ];
    ctx.textAlign = 'center';
    phases.forEach((ph) => {
      if (ph.end < 1) {
        const vx = toX(ph.end);
        ctx.save();
        ctx.setLineDash([3, 4]);
        ctx.strokeStyle = 'rgba(241, 230, 210, 0.14)';
        ctx.beginPath();
        ctx.moveTo(vx, padT);
        ctx.lineTo(vx, padT + plotH);
        ctx.stroke();
        ctx.restore();
      }
      ctx.fillStyle = '#cbbba2';
      ctx.font = '600 9.5px ui-monospace, monospace';
      ctx.fillText(ph.label, toX(ph.u), H - 14);
    });

    // Helper to stroke & fill a curve
    const drawSeries = (spawn, peak, offload, color, fillAlpha) => {
      const steps = 120;
      ctx.beginPath();
      for (let i = 0; i <= steps; i++) {
        const u = i / steps;
        const x = toX(u);
        const y = toY(evalCurve(u, spawn, peak, offload));
        if (i === 0) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      }
      ctx.strokeStyle = color;
      ctx.lineWidth = 2.6;
      ctx.stroke();

      ctx.lineTo(toX(1), toY(0));
      ctx.lineTo(toX(0), toY(0));
      ctx.closePath();
      const grad = ctx.createLinearGradient(0, padT, 0, padT + plotH);
      grad.addColorStop(0, fillAlpha);
      grad.addColorStop(1, 'rgba(0, 0, 0, 0)');
      ctx.fillStyle = grad;
      ctx.fill();
    };

    drawSeries(prof.djsSpawn, prof.djsPeak, prof.djsOffloadRAM, '#e89d6b', 'rgba(232, 157, 107, 0.18)');
    drawSeries(prof.tsSpawn, prof.tsPeak, prof.tsOffloadRAM, '#f0db4f', 'rgba(240, 219, 79, 0.16)');

    // Detect and mark exact crossover during Mutate phase if lines cross
    if (prof.tsSpawn < prof.djsSpawn && prof.tsPeak > prof.djsPeak) {
      let crossU = -1;
      for (let i = 1; i <= 120; i++) {
        const uPrev = 0.18 + ((i - 1) / 120) * 0.40;
        const uCurr = 0.18 + (i / 120) * 0.40;
        const dPrev = evalCurve(uPrev, prof.tsSpawn, prof.tsPeak, prof.tsOffloadRAM)
          - evalCurve(uPrev, prof.djsSpawn, prof.djsPeak, prof.djsOffloadRAM);
        const dCurr = evalCurve(uCurr, prof.tsSpawn, prof.tsPeak, prof.tsOffloadRAM)
          - evalCurve(uCurr, prof.djsSpawn, prof.djsPeak, prof.djsOffloadRAM);
        if (dPrev <= 0 && dCurr >= 0) {
          crossU = uCurr;
          break;
        }
      }
      if (crossU > 0) {
        const cx = toX(crossU);
        const cy = toY(evalCurve(crossU, prof.djsSpawn, prof.djsPeak, prof.djsOffloadRAM));
        ctx.save();
        ctx.fillStyle = '#18120d';
        ctx.strokeStyle = '#fff9d6';
        ctx.lineWidth = 1.6;
        ctx.beginPath();
        ctx.arc(cx, cy, 5, 0, Math.PI * 2);
        ctx.fill();
        ctx.stroke();
        const tag = 'CROSSOVER';
        ctx.font = '700 9.5px ui-monospace, monospace';
        const tw = ctx.measureText(tag).width + 10;
        const bx = Math.max(padL + 2, Math.min(padL + plotW - tw - 2, cx - tw - 8));
        const by = Math.max(padT + 2, cy - 22);
        ctx.fillStyle = 'rgba(24, 18, 13, 0.92)';
        ctx.strokeStyle = 'rgba(255, 249, 214, 0.45)';
        ctx.lineWidth = 1;
        ctx.beginPath();
        ctx.roundRect(bx, by, tw, 16, 4);
        ctx.fill();
        ctx.stroke();
        ctx.fillStyle = '#fff9d6';
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        ctx.fillText(tag, bx + tw / 2, by + 8.5);
        ctx.restore();
      }
    }

    // Peak labels on steady-state plateau
    const peakX = toX(0.68);
    const djsY = toY(prof.djsPeak);
    const tsY = toY(prof.tsPeak);
    const sep = Math.abs(djsY - tsY) < 18;
    const djsLabelY = sep ? (djsY <= tsY ? djsY - 12 : djsY + 15) : djsY - 9;
    const tsLabelY = sep ? (tsY < djsY ? tsY - 12 : tsY + 15) : tsY - 9;

    ctx.font = '700 10.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillStyle = '#f2b891';
    ctx.fillText(`djs · ${fmtKiB(prof.djsPeak)}`, peakX, Math.max(padT + 10, djsLabelY));
    ctx.fillStyle = '#f0db4f';
    ctx.fillText(`tinyscript · ${fmtKiB(prof.tsPeak)}`, peakX, Math.max(padT + 10, tsLabelY));

    // Animated tracer dot moving across the workload timeline
    const uNow = reduced ? 0.68 : ((time * 0.00014) % 1);
    const tx = toX(uNow);
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.16)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(tx, padT);
    ctx.lineTo(tx, padT + plotH);
    ctx.stroke();
    drawPacketDot(ctx, tx, toY(evalCurve(uNow, prof.djsSpawn, prof.djsPeak, prof.djsOffloadRAM)), 3.2, '#e89d6b', 1);
    drawPacketDot(ctx, tx, toY(evalCurve(uNow, prof.tsSpawn, prof.tsPeak, prof.tsOffloadRAM)), 3.2, '#f0db4f', 1);

    if (!reduced) requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}

// 2c. ROUND-ROBIN SWITCHING: 3D obelisk + interactive slow-motion zoom cutaway
// 100% XML-driven from examples/round-robin/results.xml (djs, tinyscript) and examples/ibex-memory/round-robin.xml (ibex).
// Overview: two rings rotating at the exact measured speed ratio.
// Clicking either ring (or the zoom buttons) smoothly zooms the SAME canvas into a
// slow-motion cutaway of one single session swap on the exact same 0..maxUs clock.
function mountSwitchingObelisk(el, { reduced, facts, competitor }) {
  const tsRR = facts.rr('tinyscript');
  const tsUs = 1e6 / tsRR.eventsPerSec;

  const isIbex = competitor === 'ibex';
  const compData = isIbex ? (() => {
    const m = facts.ibexBench().memory;
    const us = m.rrUsPerEvent;
    const eps = m.rrEventsPerSec;
    return {
      id: 'ibex',
      name: 'Ibex',
      us,
      eps,
      usFmt: us.toFixed(2),
      statClass: '',
      statLblStyle: ' style="color:#a8adff"',
      stroke: '#8d93ff',
      top: '#c9ccff',
      left: '#6e74f5',
      right: '#4247b0',
      gate: '#8d93ff',
      text: '#a8adff',
      pillStroke: 'rgba(141, 147, 255, 0.65)',
      hostTitle: 'RUST HOST (in-process)',
      wallLabel: 'IN-PROCESS CALL (NO WASM BOUNDARY)',
      vmLabel: (n) => `Ibex VM #${n}`,
      vmLine1: `Own heap (~${Math.round(m.rrBytesPerInstance / 1024)} KiB RSS)`,
      vmLine2: 'C computed-goto dispatch',
      stepCompact: (dur, ratio) => [
        '1. LEAVE VM #41',
        '2. CALL INTO VM #42',
        `DONE in ${dur} µs (${ratio}× faster)`,
        '3. RUN IN IBEX VM',
      ],
      stepWide: (dur, ratio, maxUs) => [
        '1. LEAVE VM #41 · finish turn in Rust host',
        '2. ENTER VM #42 · direct in-process call, no WASM hop',
        `DONE in ${dur} µs (${ratio}× faster) · waiting for tinyscript (${maxUs} µs)`,
        '3. RUN EVENT · computed-goto loop on VM #42 heap',
      ],
      footComp: (maxUs) => `Slow motion (shared 0–${maxUs} µs clock): each Ibex session is a separate Rust-hosted VM (~${Math.round(m.rrBytesPerInstance / 1024)} KiB RSS). With no WebAssembly boundary and a fast C dispatch loop, one turn finishes in ${us.toFixed(2)} µs.`,
    };
  })() : (() => {
    const djsRR = facts.rr('djs');
    const us = 1e6 / djsRR.eventsPerSec;
    const eps = djsRR.eventsPerSec;
    return {
      id: 'djs',
      name: 'djs',
      us,
      eps,
      usFmt: us.toFixed(1),
      statClass: ' compare-lab__stat--djs',
      statLblStyle: '',
      stroke: '#e89d6b',
      top: '#ffcaa4',
      left: '#cf6e38',
      right: '#8f4219',
      gate: '#e89d6b',
      text: '#f2b891',
      pillStroke: 'rgba(232, 157, 107, 0.65)',
      hostTitle: 'JS HOST (Node.js / V8)',
      wallLabel: 'JS ↔ WEBASSEMBLY BOUNDARY',
      vmLabel: (n) => `WASM Sandbox #${n}`,
      vmLine1: 'Own WASM VM + linear mem',
      vmLine2: 'Own interpreter + heap',
      stepCompact: (dur, ratio) => [
        '1. LEAVE WASM #41',
        '2. CROSS JS ↔ WASM → #42',
        `DONE in ${dur} µs (${ratio}× slower)`,
        '3. RUN IN WASM & YIELD',
      ],
      stepWide: (dur, ratio) => [
        '1. LEAVE WASM #41 · async yield back to JS host',
        '2. CROSS BOUNDARY → #42 · settle value & enter WASM',
        `DONE in ${dur} µs (${ratio}× slower)`,
        '3. INTERPRET & YIELD · run in WASM, return to JS host',
      ],
      footComp: (maxUs) => `Slow motion (shared 0–${maxUs} µs clock): every djs session is its own separate WebAssembly VM. Each turn crosses the JS-to-WebAssembly boundary, settles the event in linear memory, interprets inside WASM and yields back in ${us.toFixed(1)} µs.`,
    };
  })();

  const compUs = compData.us;
  const maxUs = Math.max(tsUs, compUs);
  const minUs = Math.min(tsUs, compUs);
  const tsFaster = tsUs <= compUs;
  const fasterRatio = maxUs / minUs;
  const maxUsFmt = maxUs >= 10 ? maxUs.toFixed(0) : maxUs.toFixed(2);
  const baseOmega = 2.65;

  const title = el.dataset.title || `Session switching speed: tinyscript vs ${compData.name}`;
  el.innerHTML = `
    <div class="compare-lab__bar">
      <div class="compare-lab__title"><strong>${title}</strong></div>
      <div class="compare-lab__controls">
        <div class="ta-seg compare-lab__presets compare-lab__presets--3" role="group" aria-label="Camera view">
          <button type="button" class="compare-lab__preset" data-view="overview" aria-pressed="true">Overview</button>
          <button type="button" class="compare-lab__preset" data-view="tinyscript" aria-pressed="false">tinyscript</button>
          <button type="button" class="compare-lab__preset" data-view="${compData.id}" aria-pressed="false">${compData.name}</button>
        </div>
        <button class="compare-lab__toggle" type="button" aria-pressed="${reduced ? 'true' : 'false'}">${reduced ? 'Play' : 'Pause'}</button>
      </div>
    </div>
    <div class="compare-lab__summary-strip">
      <div class="compare-lab__stat compare-lab__stat--ts">
        <span class="compare-lab__stat-lbl">tinyscript switch</span>
        <strong class="compare-lab__stat-val">${tsUs.toFixed(2)} µs / event</strong>
        <span class="compare-lab__stat-sub">${Math.round(tsRR.eventsPerSec).toLocaleString()} events/s · <span data-ticks="ts">0 turns</span></span>
      </div>
      <div class="compare-lab__stat${compData.statClass}">
        <span class="compare-lab__stat-lbl"${compData.statLblStyle}>${compData.name} switch</span>
        <strong class="compare-lab__stat-val">${compData.usFmt} µs / event</strong>
        <span class="compare-lab__stat-sub">${Math.round(compData.eps).toLocaleString()} events/s · <span data-ticks="comp">0 turns</span></span>
      </div>
      <div class="compare-lab__stat compare-lab__stat--verdict">
        <span class="compare-lab__stat-lbl">Rotation speed</span>
        <strong class="compare-lab__stat-val" ${tsFaster ? 'data-tone="ts"' : 'style="color:#a8adff"'}>${tsFaster ? `tinyscript (${fasterRatio.toFixed(1)}× faster)` : `${compData.name} (${fasterRatio.toFixed(1)}× faster)`}</strong>
        <span class="compare-lab__stat-sub" data-view-hint>Click either ring to zoom in</span>
      </div>
    </div>
    <div class="compare-lab__chart-wrap">
      <canvas class="compare-lab__canvas compare-lab__canvas--obelisk" aria-label="Interactive 3D obelisk comparing tinyscript and ${compData.name} session switching speed; click either ring to zoom in on a slow-motion swap"></canvas>
    </div>
    <p class="compare-lab__foot-note" data-foot-note>
      Each cube is one user's isolated script waiting for its turn. Every time a cube crosses the diamond in front, the runtime swaps it in, runs one event and moves to the next. Click either ring to zoom in and watch one swap in slow motion.
    </p>
  `;

  const canvas = el.querySelector('canvas');
  const toggleBtn = el.querySelector('.compare-lab__toggle');
  const viewBtns = [...el.querySelectorAll('[data-view]')];
  const tsTicksEl = el.querySelector('[data-ticks="ts"]');
  const compTicksEl = el.querySelector('[data-ticks="comp"]');
  const hintEl = el.querySelector('[data-view-hint]');
  const footEl = el.querySelector('[data-foot-note]');

  const footNotes = {
    overview: `Each cube is one user's isolated script waiting for its turn. Every time a cube crosses the diamond in front, the runtime swaps it in, runs one event and moves to the next. Click either ring to zoom in and watch one swap in slow motion.`,
    tinyscript: `Slow motion (shared 0–${maxUsFmt} µs clock): tinyscript keeps one shared engine and compiled bytecode hot in the same process. Swapping sessions only moves a heap pointer, finishing one event in ${tsUs.toFixed(2)} µs.`,
    [compData.id]: compData.footComp(maxUsFmt),
  };

  const rings = [
    {
      id: 'tinyscript',
      label: `tinyscript · ${tsUs.toFixed(2)} µs`,
      stroke: '#f0db4f',
      top: '#fff299',
      left: '#e6c935',
      right: '#9c8618',
      gate: '#4ad695',
      text: '#f0db4f',
      radiusScale: 0.78,
      boxes: 14,
      yFrac: 0.36,
      omega: tsFaster ? baseOmega : baseOmega / fasterRatio,
      angle: 0.25,
      angleAccum: 0,
      gateFlash: 0,
      ticks: 0,
      el: tsTicksEl,
    },
    {
      id: compData.id,
      label: `${compData.name} · ${compData.usFmt} µs`,
      stroke: compData.stroke,
      top: compData.top,
      left: compData.left,
      right: compData.right,
      gate: compData.gate,
      text: compData.text,
      radiusScale: 1.0,
      boxes: 14,
      yFrac: 0.67,
      omega: tsFaster ? baseOmega / fasterRatio : baseOmega,
      angle: 0.25,
      angleAccum: 0,
      gateFlash: 0,
      ticks: 0,
      el: compTicksEl,
    },
  ];

  let playing = !reduced;
  let lastT = 0;
  let viewMode = 'overview'; // 'overview' | 'tinyscript' | compData.id
  let activeZoomTarget = 'tinyscript';
  let zoomProgress = 0; // 0 = overview, 1 = zoomed cutaway
  let hoveredRing = null;
  let slowClockUs = 0; // shared 0..maxUs slow-mo clock
  let hitTargets = []; // updated each frame for canvas click/hover hit-testing
  let backBtnBox = null;
  let switchBtnBox = null;

  const setView = (next) => {
    viewMode = next;
    if (next !== 'overview') {
      activeZoomTarget = next;
      slowClockUs = 0;
    }
    viewBtns.forEach((b) => b.setAttribute('aria-pressed', String(b.dataset.view === viewMode)));
    hintEl.textContent = viewMode === 'overview'
      ? 'Click either ring to zoom in'
      : 'Slow-mo swap · click canvas to zoom out';
    footEl.textContent = footNotes[viewMode];
    if (!playing) requestAnimationFrame(frame);
  };

  viewBtns.forEach((b) => b.addEventListener('click', () => setView(b.dataset.view)));

  toggleBtn.addEventListener('click', () => {
    playing = !playing;
    toggleBtn.setAttribute('aria-pressed', String(!playing));
    toggleBtn.textContent = playing ? 'Pause' : 'Play';
    if (playing) {
      lastT = 0;
      requestAnimationFrame(frame);
    }
  });

  const pointInBox = (px, py, b) => b && px >= b.x && px <= b.x + b.w && py >= b.y && py <= b.y + b.h;

  const findRingAt = (px, py) => {
    for (const ht of hitTargets) {
      if (pointInBox(px, py, ht.pill)) return ht.id;
      const dx = (px - ht.cx) / ht.rx;
      const dy = (py - ht.cy) / ht.ry;
      const dist = Math.hypot(dx, dy);
      if (dist > 0.72 && dist < 1.28) return ht.id;
    }
    return null;
  };

  const canvasCoords = (e) => {
    const rect = canvas.getBoundingClientRect();
    return { x: e.clientX - rect.left, y: e.clientY - rect.top };
  };

  canvas.addEventListener('mousemove', (e) => {
    const { x, y } = canvasCoords(e);
    if (viewMode === 'overview') {
      const hit = findRingAt(x, y);
      hoveredRing = hit;
      canvas.style.cursor = hit ? 'pointer' : 'default';
    } else {
      hoveredRing = null;
      canvas.style.cursor = (pointInBox(x, y, backBtnBox) || pointInBox(x, y, switchBtnBox))
        ? 'pointer'
        : 'zoom-out';
    }
  });

  canvas.addEventListener('mouseleave', () => {
    hoveredRing = null;
    canvas.style.cursor = 'default';
  });

  canvas.addEventListener('click', (e) => {
    const { x, y } = canvasCoords(e);
    if (viewMode === 'overview') {
      const hit = findRingAt(x, y);
      if (hit) setView(hit);
    } else if (pointInBox(x, y, switchBtnBox)) {
      setView(activeZoomTarget === 'tinyscript' ? compData.id : 'tinyscript');
    } else {
      setView('overview');
    }
  });

  const drawCube3D = (ctx, x, y, size, top, left, right, alpha, lit) => {
    const w = size * 0.92;
    const h = size * 0.52;
    const d = size * 0.64;
    if (lit) {
      ctx.save();
      ctx.globalAlpha = 0.45;
      const g = ctx.createRadialGradient(x, y, 1, x, y, size * 2.2);
      g.addColorStop(0, top);
      g.addColorStop(1, 'rgba(0,0,0,0)');
      ctx.fillStyle = g;
      ctx.beginPath();
      ctx.arc(x, y, size * 2.2, 0, Math.PI * 2);
      ctx.fill();
      ctx.restore();
    }
    drawIsoBox(ctx, x, y, w, h, d, top, left, right, alpha);
  };

  const drawRingArc = (ctx, cx, cy, rx, ry, a0, a1, color, width, alpha) => {
    ctx.save();
    ctx.strokeStyle = color;
    ctx.lineWidth = width;
    ctx.globalAlpha = alpha;
    ctx.beginPath();
    ctx.ellipse(cx, cy, rx, ry, 0, a0, a1);
    ctx.stroke();
    ctx.restore();
  };

  const drawStoneObelisk = (ctx, cx, yBase, yPeak, halfBot, halfTop, bands) => {
    const capH = 20;
    const shaftTop = yPeak + capH;
    ctx.save();

    const shadowG = ctx.createRadialGradient(cx, yBase + 4, 6, cx, yBase + 4, halfBot * 3.8);
    shadowG.addColorStop(0, 'rgba(0, 0, 0, 0.65)');
    shadowG.addColorStop(1, 'rgba(0, 0, 0, 0)');
    ctx.fillStyle = shadowG;
    ctx.beginPath();
    ctx.ellipse(cx, yBase + 6, halfBot * 3.6, 14, 0, 0, Math.PI * 2);
    ctx.fill();

    drawIsoBox(ctx, cx, yBase + 7, halfBot + 14, 10, 9, '#362e26', '#251f19', '#17120e', 1);
    drawIsoBox(ctx, cx, yBase + 1, halfBot + 7, 7, 6, '#42382e', '#2d251e', '#1c1611', 1);

    const leftGrad = ctx.createLinearGradient(cx - halfBot, shaftTop, cx, yBase);
    leftGrad.addColorStop(0, '#443b31');
    leftGrad.addColorStop(0.5, '#312922');
    leftGrad.addColorStop(1, '#231d17');
    ctx.beginPath();
    ctx.moveTo(cx, shaftTop + 5);
    ctx.lineTo(cx - halfTop, shaftTop);
    ctx.lineTo(cx - halfBot, yBase);
    ctx.lineTo(cx, yBase + 7);
    ctx.closePath();
    ctx.fillStyle = leftGrad;
    ctx.fill();

    const rightGrad = ctx.createLinearGradient(cx, shaftTop, cx + halfBot, yBase);
    rightGrad.addColorStop(0, '#27201a');
    rightGrad.addColorStop(0.5, '#1b1611');
    rightGrad.addColorStop(1, '#130f0c');
    ctx.beginPath();
    ctx.moveTo(cx, shaftTop + 5);
    ctx.lineTo(cx + halfTop, shaftTop);
    ctx.lineTo(cx + halfBot, yBase);
    ctx.lineTo(cx, yBase + 7);
    ctx.closePath();
    ctx.fillStyle = rightGrad;
    ctx.fill();

    for (const band of bands) {
      const f = Math.max(0, Math.min(1, (yBase - band.y) / (yBase - shaftTop)));
      const hw = halfBot + (halfTop - halfBot) * f;
      ctx.save();
      ctx.strokeStyle = band.color;
      ctx.lineWidth = band.isOurs ? 2.4 : 1.7;
      ctx.globalAlpha = band.isOurs ? 0.95 : 0.78;
      ctx.beginPath();
      ctx.moveTo(cx - hw, band.y);
      ctx.lineTo(cx, band.y + 5.5);
      ctx.lineTo(cx + hw, band.y);
      ctx.stroke();
      ctx.restore();
    }

    ctx.beginPath();
    ctx.moveTo(cx, yPeak);
    ctx.lineTo(cx - halfTop, shaftTop);
    ctx.lineTo(cx, shaftTop + 5);
    ctx.closePath();
    ctx.fillStyle = '#5c4f41';
    ctx.fill();

    ctx.beginPath();
    ctx.moveTo(cx, yPeak);
    ctx.lineTo(cx + halfTop, shaftTop);
    ctx.lineTo(cx, shaftTop + 5);
    ctx.closePath();
    ctx.fillStyle = '#2d251d';
    ctx.fill();

    ctx.strokeStyle = 'rgba(240, 219, 79, 0.25)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(cx, yPeak);
    ctx.lineTo(cx - halfTop, shaftTop);
    ctx.lineTo(cx - halfBot, yBase);
    ctx.stroke();

    ctx.strokeStyle = 'rgba(241, 230, 210, 0.24)';
    ctx.beginPath();
    ctx.moveTo(cx, yPeak);
    ctx.lineTo(cx, yBase + 7);
    ctx.stroke();

    ctx.restore();
  };

  // Slow-motion cutaway rendered directly on the same canvas when zoomed into a ring
  const drawZoomCutaway = (ctx, W, H, alpha) => {
    const isTs = activeZoomTarget === 'tinyscript';
    const compact = W < 470;
    const cycleUs = maxUs * 1.16; // shared 0..maxUs clock + brief pause before repeat
    const tUs = reduced ? (isTs ? tsUs * 0.75 : compUs * 0.62) : (slowClockUs % cycleUs);
    const engineDur = isTs ? tsUs : compUs;
    const stageP = Math.min(1, tUs / engineDur);
    const finished = tUs >= engineDur;

    ctx.save();
    ctx.globalAlpha = alpha;

    // Top HUD buttons inside canvas: Back to overview + Switch engine
    ctx.font = '700 9.5px ui-monospace, monospace';
    const backLbl = '← Overview';
    const switchLbl = isTs ? `Inspect ${compData.name} →` : 'Inspect tinyscript →';
    const bw = ctx.measureText(backLbl).width + 16;
    const sw = ctx.measureText(switchLbl).width + 16;
    backBtnBox = { x: 14, y: 12, w: bw, h: 22 };
    switchBtnBox = { x: W - sw - 14, y: 12, w: sw, h: 22 };

    const drawCanvasBtn = (b, txt, stroke, fg) => {
      ctx.fillStyle = 'rgba(20, 15, 11, 0.92)';
      ctx.strokeStyle = stroke;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.roundRect(b.x, b.y, b.w, b.h, 5);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = fg;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(txt, b.x + b.w / 2, b.y + b.h / 2 + 0.5);
    };
    drawCanvasBtn(backBtnBox, backLbl, 'rgba(241, 230, 210, 0.3)', '#f1e6d2');
    drawCanvasBtn(switchBtnBox, switchLbl, isTs ? compData.pillStroke : 'rgba(240, 219, 79, 0.65)', isTs ? compData.text : '#f0db4f');

    const cx = W * 0.5;
    const phaseIdx = finished ? 2 : (stageP < 0.28 ? 0 : (stageP < 0.62 ? 1 : 2));

    if (isTs) {
      // TINYSCRIPT CUTAWAY: 1 stationary shared engine + pointer swap between compact heaps
      const engY = 82;
      const engW = compact ? 186 : 238;
      const engH = 44;
      ctx.fillStyle = 'rgba(240, 219, 79, 0.1)';
      ctx.strokeStyle = '#f0db4f';
      ctx.lineWidth = 1.6;
      ctx.beginPath();
      ctx.roundRect(cx - engW / 2, engY - engH / 2, engW, engH, 7);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#f0db4f';
      ctx.font = '700 10.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText('ONE SHARED ENGINE + BYTECODE', cx, engY - 6);
      ctx.fillStyle = '#cbbba2';
      ctx.font = '500 9px ui-monospace, monospace';
      ctx.fillText('Stays hot in C11 · never copied', cx, engY + 10);

      const trackY = 196;
      const slideP = phaseIdx === 0 ? easeInOut(stageP / 0.28) : 1;
      const span = compact ? 112 : 168;
      const x41 = cx - slideP * span;
      const x42 = cx + (1 - slideP) * span;
      const x43 = cx + (2 - slideP) * span;

      ctx.strokeStyle = 'rgba(240, 219, 79, 0.14)';
      ctx.setLineDash([4, 4]);
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(28, trackY);
      ctx.lineTo(W - 28, trackY);
      ctx.stroke();
      ctx.setLineDash([]);

      const drawHeap = (x, label, active) => {
        if (x < 34 || x > W - 34) return;
        const glow = active && phaseIdx === 2;
        drawIsoBox(
          ctx,
          x,
          trackY,
          26,
          15,
          15,
          glow ? '#7be3b0' : (active ? '#f0db4f' : '#574e41'),
          glow ? '#3fa37a' : (active ? '#c9b434' : '#3a342b'),
          glow ? '#1f5e45' : (active ? '#8a791c' : '#24201a'),
          active ? 1 : 0.65,
        );
        ctx.fillStyle = active ? '#faf6ee' : '#9a8c7a';
        ctx.font = '700 9.5px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText(label, x, trackY + 30);
      };
      drawHeap(x41, 'Session #41', false);
      drawHeap(x42, 'Session #42', true);
      drawHeap(x43, 'Session #43', false);

      const attachTargetX = phaseIdx === 0 ? x41 : x42;
      const tetherAlpha = phaseIdx === 0 ? Math.max(0.15, 1 - slideP * 1.1) : 1;
      ctx.save();
      ctx.strokeStyle = phaseIdx === 2 ? '#4ad695' : '#f0db4f';
      ctx.globalAlpha = tetherAlpha;
      ctx.lineWidth = phaseIdx === 2 ? 2.4 : 1.8;
      ctx.beginPath();
      ctx.moveTo(cx, engY + engH / 2 + 2);
      ctx.lineTo(attachTargetX, trackY - 18);
      ctx.stroke();
      if (phaseIdx === 1) {
        const snapP = easeInOut((stageP - 0.28) / 0.34);
        const py = (engY + engH / 2 + 2) + (trackY - 18 - (engY + engH / 2 + 2)) * snapP;
        drawPacketDot(ctx, cx, py, 3.6, '#f0db4f', 1);
      } else if (phaseIdx === 2 && !finished) {
        const runP = (stageP - 0.62) / 0.38;
        const py = (engY + engH / 2 + 2) + (trackY - 18 - (engY + engH / 2 + 2)) * Math.abs(Math.sin(runP * Math.PI));
        drawPacketDot(ctx, cx, py, 4.2, '#4ad695', 1);
      }
      ctx.restore();

      const doneWide = tsFaster
        ? `DONE in ${tsUs.toFixed(2)} µs · waiting for ${compData.name} clock (${maxUsFmt} µs)`
        : `DONE in ${tsUs.toFixed(2)} µs (${fasterRatio.toFixed(1)}× slower than ${compData.name})`;
      const stepLabels = compact
        ? [
          '1. DETACH #41 (pointer)',
          '2. ATTACH #42 (zero copy)',
          finished ? `DONE in ${tsUs.toFixed(2)} µs` : '3. RUN EVENT IN C11',
        ]
        : [
          '1. DETACH #41 · unhook heap pointer (zero copy)',
          '2. ATTACH #42 · point shared engine at #42 heap',
          finished ? doneWide : '3. RUN EVENT · execute bytecode directly in C11',
        ];
      const lbl = stepLabels[phaseIdx];
      ctx.font = compact ? '700 9px ui-monospace, monospace' : '700 10px ui-monospace, monospace';
      const lw = ctx.measureText(lbl).width + 16;
      ctx.fillStyle = 'rgba(20, 15, 11, 0.94)';
      ctx.beginPath();
      ctx.roundRect(cx - lw / 2, 136, lw, 19, 4);
      ctx.fill();
      ctx.fillStyle = finished ? '#7be3b0' : '#f0db4f';
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(lbl, cx, 146);
    } else {
      // COMPETITOR CUTAWAY: Host above + call boundary + separate standalone VMs below
      const hostY = 74;
      const hostW = compact ? 180 : 226;
      const hostH = 34;
      ctx.fillStyle = 'rgba(241, 230, 210, 0.06)';
      ctx.strokeStyle = 'rgba(241, 230, 210, 0.36)';
      ctx.lineWidth = 1.2;
      ctx.beginPath();
      ctx.roundRect(cx - hostW / 2, hostY - hostH / 2, hostW, hostH, 6);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#faf6ee';
      ctx.font = '700 10px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(compData.hostTitle, cx, hostY + 1);

      const wallY = 126;
      ctx.save();
      ctx.setLineDash([6, 4]);
      ctx.strokeStyle = compData.pillStroke;
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.moveTo(26, wallY);
      ctx.lineTo(W - 26, wallY);
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.restore();

      const vmY = 194;
      const slideP = phaseIdx === 0 ? easeInOut(stageP / 0.28) : 1;
      const span = compact ? 148 : 210;
      const x41 = cx - slideP * span;
      const x42 = cx + (1 - slideP) * span;

      const drawSandboxVM = (x, label, active) => {
        if (x < 50 || x > W - 50) return;
        const bw2 = compact ? 132 : 166;
        const bh2 = 54;
        ctx.save();
        ctx.globalAlpha = active ? 1 : 0.45;
        ctx.fillStyle = active
          ? (isIbex ? 'rgba(141, 147, 255, 0.14)' : 'rgba(232, 157, 107, 0.14)')
          : (isIbex ? 'rgba(141, 147, 255, 0.05)' : 'rgba(232, 157, 107, 0.05)');
        ctx.strokeStyle = active ? compData.stroke : compData.pillStroke;
        ctx.lineWidth = active ? 1.6 : 1;
        ctx.beginPath();
        ctx.roundRect(x - bw2 / 2, vmY - bh2 / 2, bw2, bh2, 7);
        ctx.fill();
        ctx.stroke();
        ctx.fillStyle = compData.text;
        ctx.font = '700 9.5px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText(label, x, vmY - 10);
        ctx.fillStyle = '#cbbba2';
        ctx.font = '500 8.5px ui-monospace, monospace';
        ctx.fillText(compData.vmLine1, x, vmY + 5);
        ctx.fillText(compData.vmLine2, x, vmY + 18);
        ctx.restore();
      };
      drawSandboxVM(x41, compData.vmLabel(41), false);
      drawSandboxVM(x42, compData.vmLabel(42), true);

      if (phaseIdx === 1) {
        const p = easeInOut((stageP - 0.28) / 0.34);
        ctx.strokeStyle = compData.pillStroke;
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(cx, hostY + hostH / 2 + 2);
        ctx.lineTo(cx, vmY - 28);
        ctx.stroke();
        const py = (hostY + hostH / 2 + 2) + (vmY - 28 - (hostY + hostH / 2 + 2)) * p;
        drawPacketDot(ctx, cx, py, 4.0, compData.stroke, 1);
      } else if (phaseIdx === 2) {
        const p = Math.min(1, (stageP - 0.62) / 0.38);
        ctx.strokeStyle = compData.pillStroke;
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(cx, vmY - 28);
        ctx.lineTo(cx, hostY + hostH / 2 + 2);
        ctx.stroke();
        const py = (vmY - 28) - (vmY - 28 - (hostY + hostH / 2 + 2)) * p;
        drawPacketDot(ctx, cx, py, 4.0, compData.text, 1);
      }

      const wallLbl = compData.wallLabel;
      ctx.font = '700 9px ui-monospace, monospace';
      const wlw = ctx.measureText(wallLbl).width + 14;
      ctx.fillStyle = 'rgba(24, 18, 13, 0.96)';
      ctx.beginPath();
      ctx.roundRect(cx - wlw / 2, wallY - 8, wlw, 16, 4);
      ctx.fill();
      ctx.fillStyle = compData.text;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(wallLbl, cx, wallY + 0.5);

      const sArr = compact
        ? compData.stepCompact(compData.usFmt, fasterRatio.toFixed(1))
        : compData.stepWide(compData.usFmt, fasterRatio.toFixed(1), maxUsFmt);
      const lbl = phaseIdx === 2 ? (finished ? sArr[2] : sArr[3]) : sArr[phaseIdx];
      ctx.font = compact ? '700 9px ui-monospace, monospace' : '700 10px ui-monospace, monospace';
      const lw = ctx.measureText(lbl).width + 16;
      ctx.fillStyle = 'rgba(20, 15, 11, 0.94)';
      ctx.beginPath();
      ctx.roundRect(cx - lw / 2, 142, lw, 19, 4);
      ctx.fill();
      ctx.fillStyle = compData.text;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(lbl, cx, 152);
    }

    // Shared 0..maxUs slow-motion time bar at bottom of canvas
    const barL = compact ? 22 : 68;
    const barW = W - barL * 2;
    const barY = H - 36;
    const barH = 8;
    const clockFrac = Math.min(1, tUs / maxUs);
    const doneFrac = Math.min(1, engineDur / maxUs);

    ctx.fillStyle = 'rgba(255, 255, 255, 0.08)';
    ctx.beginPath();
    ctx.roundRect(barL, barY, barW, barH, 4);
    ctx.fill();

    const fillFrac = Math.min(clockFrac, doneFrac);
    ctx.fillStyle = isTs ? '#4ad695' : compData.stroke;
    ctx.beginPath();
    ctx.roundRect(barL, barY, Math.max(4, barW * fillFrac), barH, 4);
    ctx.fill();

    // Marker tick at the faster engine's completion time on BOTH views
    const minMarkX = barL + barW * (minUs / maxUs);
    ctx.strokeStyle = tsFaster ? '#f0db4f' : compData.stroke;
    ctx.lineWidth = 1.4;
    ctx.beginPath();
    ctx.moveTo(minMarkX, barY - 4);
    ctx.lineTo(minMarkX, barY + barH + 4);
    ctx.stroke();

    const headX = barL + barW * clockFrac;
    ctx.fillStyle = '#faf6ee';
    ctx.beginPath();
    ctx.arc(headX, barY + barH / 2, 4, 0, Math.PI * 2);
    ctx.fill();

    ctx.font = '600 9px ui-monospace, monospace';
    ctx.fillStyle = '#a99b88';
    ctx.textAlign = 'left';
    ctx.fillText('0 µs', barL, barY + 21);
    ctx.fillStyle = tsFaster ? '#f0db4f' : compData.text;
    ctx.textAlign = 'center';
    const minLabel = tsFaster ? `tinyscript ${tsUs.toFixed(2)} µs` : `${compData.name} ${compData.usFmt} µs`;
    ctx.fillText(minLabel, Math.max(barL + 58, Math.min(barL + barW - 58, minMarkX)), barY - 8);
    ctx.fillStyle = tsFaster ? compData.text : '#f0db4f';
    ctx.textAlign = 'right';
    const maxLabel = tsFaster ? `${compData.name} ${compData.usFmt} µs` : `tinyscript ${tsUs.toFixed(2)} µs`;
    ctx.fillText(maxLabel, barL + barW, barY + 21);

    ctx.restore();
  };

  const frame = (time) => {
    const dt = lastT ? Math.min(0.05, Math.max(0, (time - lastT) / 1000)) : 0.016;
    lastT = time;

    const zoomTarget = viewMode === 'overview' ? 0 : 1;
    if (reduced) {
      zoomProgress = zoomTarget;
    } else {
      zoomProgress += (zoomTarget - zoomProgress) * Math.min(1, dt * 8.5);
      if (Math.abs(zoomProgress - zoomTarget) < 0.004) zoomProgress = zoomTarget;
    }

    if (playing && zoomProgress > 0.1) {
      // Scale slow-motion clock so one full 0..maxUs sweep takes ~3.2 s
      slowClockUs += dt * (maxUs / 3.2);
    }

    const { ctx, W, H } = prepCanvas(canvas);
    drawGrid(ctx, W, H);

    const compact = W < 470;
    const cx = W * 0.5;
    const yPeak = 18;
    const yBase = H - 30;
    const baseR = Math.min(W * (compact ? 0.37 : 0.28), 210);

    const computed = rings.map((r) => {
      if (playing) {
        const dA = r.omega * dt;
        r.angle = (r.angle + dA) % (Math.PI * 2);
        r.angleAccum += dA;
        const nextTicks = Math.floor((r.angleAccum / (Math.PI * 2)) * r.boxes);
        if (nextTicks > r.ticks) {
          r.ticks = nextTicks;
          r.gateFlash = 1;
          r.el.textContent = `${r.ticks.toLocaleString()} ${r.ticks === 1 ? 'turn' : 'turns'}`;
        }
      }
      const cy = yPeak + (yBase - yPeak) * r.yFrac;
      const rx = baseR * r.radiusScale;
      const ry = rx * 0.28;
      const backBoxes = [];
      const frontBoxes = [];
      let activeHit = false;

      for (let k = 0; k < r.boxes; k++) {
        const theta = (r.angle + (k / r.boxes) * Math.PI * 2) % (Math.PI * 2);
        const cosT = Math.cos(theta);
        const sinT = Math.sin(theta);
        const bx = cx + cosT * rx;
        const by = cy + sinT * ry;
        const persp = 0.70 + 0.38 * ((sinT + 1) * 0.5);
        const inGate = sinT > 0.965 && Math.abs(cosT) < 0.16;
        if (inGate) activeHit = true;
        const entry = {
          x: bx,
          y: by,
          depth: sinT,
          size: (r.id === 'tinyscript' ? 10.2 : 9.0) * persp,
          alpha: 0.42 + 0.58 * ((sinT + 1) * 0.5),
          lit: inGate,
        };
        if (sinT < 0) backBoxes.push(entry);
        else frontBoxes.push(entry);
      }

      if (!activeHit && r.gateFlash > 0) {
        r.gateFlash = Math.max(0, r.gateFlash - dt * 4.2);
      } else if (activeHit) {
        r.gateFlash = Math.max(r.gateFlash, 0.7);
      }

      backBoxes.sort((a, b) => a.depth - b.depth);
      frontBoxes.sort((a, b) => a.depth - b.depth);
      return { r, cy, rx, ry, backBoxes, frontBoxes };
    });

    if (zoomProgress < 0.99) {
      const ovAlpha = Math.max(0, 1 - zoomProgress * 1.45);
      const focusRing = computed.find((f) => f.r.id === activeZoomTarget) || computed[0];
      const focusY = focusRing.cy + focusRing.ry;
      const camScale = 1 + easeInOut(zoomProgress) * 1.65;

      ctx.save();
      ctx.globalAlpha = ovAlpha;
      ctx.translate(cx, focusY);
      ctx.scale(camScale, camScale);
      ctx.translate(-cx, -focusY);

      hitTargets = [];

      for (const f of computed) {
        const isHov = hoveredRing === f.r.id;
        drawRingArc(ctx, cx, f.cy, f.rx, f.ry, Math.PI, Math.PI * 2, f.r.stroke, isHov ? 2.4 : (f.r.id === 'tinyscript' ? 1.8 : 1.3), isHov ? 0.55 : 0.34);
        for (const b of f.backBoxes) {
          drawCube3D(ctx, b.x, b.y, b.size, f.r.top, f.r.left, f.r.right, b.alpha * 0.72, false);
        }
      }

      drawStoneObelisk(
        ctx,
        cx,
        yBase,
        yPeak,
        compact ? 18 : 22,
        compact ? 9 : 11,
        computed.map((f) => ({ y: f.cy, color: f.r.stroke, isOurs: f.r.id === 'tinyscript' })),
      );

      ctx.save();
      ctx.setLineDash([2, 4]);
      ctx.strokeStyle = 'rgba(240, 219, 79, 0.22)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(cx, yPeak + 34);
      ctx.lineTo(cx, yBase + 6);
      ctx.stroke();
      ctx.restore();

      for (const f of computed) {
        const isHov = hoveredRing === f.r.id;
        drawRingArc(ctx, cx, f.cy, f.rx, f.ry, 0, Math.PI, f.r.stroke, isHov ? 2.8 : (f.r.id === 'tinyscript' ? 2.1 : 1.5), isHov ? 1 : 0.85);
        for (const b of f.frontBoxes) {
          drawCube3D(ctx, b.x, b.y, b.size, f.r.top, f.r.left, f.r.right, b.alpha, b.lit);
        }

        const gy = f.cy + f.ry;
        const pulse = f.r.gateFlash;
        ctx.save();
        if (pulse > 0.05) {
          const g = ctx.createRadialGradient(cx, gy, 1, cx, gy, 14 + pulse * 10);
          g.addColorStop(0, f.r.gate);
          g.addColorStop(1, 'rgba(0,0,0,0)');
          ctx.globalAlpha = 0.6 * pulse * ovAlpha;
          ctx.fillStyle = g;
          ctx.beginPath();
          ctx.arc(cx, gy, 14 + pulse * 10, 0, Math.PI * 2);
          ctx.fill();
        }
        ctx.globalAlpha = ovAlpha;
        ctx.fillStyle = pulse > 0.2 ? '#fff9d6' : f.r.gate;
        ctx.strokeStyle = '#120d09';
        ctx.lineWidth = 1.4;
        ctx.beginPath();
        ctx.moveTo(cx, gy - 6);
        ctx.lineTo(cx + 6, gy);
        ctx.lineTo(cx, gy + 6);
        ctx.lineTo(cx - 6, gy);
        ctx.closePath();
        ctx.fill();
        ctx.stroke();
        ctx.restore();

        const pillText = `${f.r.label} ↗`;
        const lx = compact ? 14 : Math.min(W - 178, cx + f.rx + 18);
        const ly = compact ? f.cy - f.ry - 14 : f.cy;
        ctx.save();
        ctx.font = '700 10px ui-monospace, monospace';
        const tw = ctx.measureText(pillText).width + 14;
        const boxX = compact ? lx : Math.min(W - tw - 12, lx);
        if (!compact) {
          ctx.strokeStyle = f.r.stroke;
          ctx.globalAlpha = (isHov ? 0.85 : 0.45) * ovAlpha;
          ctx.lineWidth = isHov ? 1.5 : 1;
          ctx.beginPath();
          ctx.moveTo(cx + f.rx + 4, f.cy);
          ctx.lineTo(boxX - 2, f.cy);
          ctx.stroke();
        }
        ctx.globalAlpha = ovAlpha;
        ctx.fillStyle = isHov ? 'rgba(38, 30, 22, 0.98)' : 'rgba(20, 15, 11, 0.9)';
        ctx.strokeStyle = f.r.stroke;
        ctx.lineWidth = isHov ? 1.6 : 1;
        ctx.beginPath();
        ctx.roundRect(boxX, ly - 10, tw, 20, 4);
        ctx.fill();
        ctx.stroke();
        ctx.fillStyle = f.r.text;
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        ctx.fillText(pillText, boxX + tw / 2, ly + 0.5);
        ctx.restore();

        hitTargets.push({
          id: f.r.id,
          cx,
          cy: f.cy,
          rx: f.rx,
          ry: f.ry,
          pill: { x: boxX, y: ly - 10, w: tw, h: 20 },
        });
      }

      ctx.fillStyle = '#a99b88';
      ctx.font = '600 9px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText('EXECUTION GATE · CLICK EITHER RING TO ZOOM IN', cx, H - 8);
      ctx.restore();
    }

    if (zoomProgress > 0.25) {
      const cutAlpha = Math.min(1, (zoomProgress - 0.25) / 0.75);
      drawZoomCutaway(ctx, W, H, easeInOut(cutAlpha));
    }

    if (playing || Math.abs(zoomProgress - zoomTarget) > 0.004) {
      requestAnimationFrame(frame);
    }
  };
  requestAnimationFrame(frame);
}

function mountDjsSwitching(el, opts) {
  return mountSwitchingObelisk(el, { ...opts, competitor: 'djs' });
}

function mountIbexSwitching(el, opts) {
  return mountSwitchingObelisk(el, { ...opts, competitor: 'ibex' });
}

// 3. QUICKJS-WASI: Per-instance WASI module & ambient syscalls vs single message boundary
function mountWASIBoundary(el, { reduced, facts }) {
  const wasiIdle = facts.fact('memory.quickjs-wasi.idle');
  const ui = buildShell(el, {
    title: el.dataset.title || 'WASI syscall surface vs message-only host boundary',
    leftName: 'quickjs-wasi',
    leftCaption: `Each WASI instance allocates ${wasiIdle} of linear memory and maps ambient POSIX-like syscalls.`,
    rightCaption: 'One linked core with zero ambient syscalls: every external call crosses one message port.',
    controlsHTML: `<button class="compare-lab__toggle" type="button" aria-pressed="false">Send host call</button>`,
  });
  ui.mL.textContent = 'WASI imports';
  ui.mR.textContent = '1 host import';
  let pulseAt = 0;
  el.querySelector('.compare-lab__toggle').addEventListener('click', () => { pulseAt = performance.now(); });

  const syscalls = ['fd_read', 'fd_write', 'clock_get', 'random_get', 'environ'];
  const frame = (time) => {
    const { ctx, W, H } = prepCanvas(ui.cL);
    drawGrid(ctx, W, H);
    drawIsoBox(ctx, W * 0.28, H * 0.56, 36, 22, 26, '#e5736e', '#b8423d', '#872b27');
    ctx.fillStyle = '#f5a5a2';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText(`${wasiIdle} .wasm`, W * 0.28, H * 0.56 + 38);

    syscalls.forEach((name, i) => {
      const y = 36 + i * 36;
      ctx.strokeStyle = 'rgba(229, 115, 110, 0.35)';
      ctx.beginPath(); ctx.moveTo(W * 0.42, H * 0.52); ctx.lineTo(W * 0.68, y); ctx.stroke();
      const t = reduced ? 0.5 : (time * 0.0006 + i * 0.19) % 1;
      const px = W * 0.42 + (W * 0.26) * t;
      const py = H * 0.52 + (y - H * 0.52) * t;
      drawPacketDot(ctx, px, py, 2.2, '#e5736e', 0.9);
      ctx.fillStyle = '#e0b8b6';
      ctx.font = '600 10px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText(name, W * 0.71, y + 4);
    });

    const r = prepCanvas(ui.cR);
    drawGrid(r.ctx, r.W, r.H);
    drawIsoBox(r.ctx, r.W * 0.24, r.H * 0.56, 26, 18, 18, '#f0db4f', '#5fae8f', '#194d3d');
    r.ctx.fillStyle = '#f0db4f';
    r.ctx.font = '700 9.5px ui-monospace, monospace';
    r.ctx.textAlign = 'center';
    r.ctx.fillText('tinyscript', r.W * 0.24, r.H * 0.56 + 34);

    // Single crisp message bridge
    r.ctx.strokeStyle = 'rgba(240, 219, 79, 0.45)';
    r.ctx.lineWidth = 2;
    r.ctx.beginPath(); r.ctx.moveTo(r.W * 0.34, r.H * 0.52); r.ctx.lineTo(r.W * 0.68, r.H * 0.52); r.ctx.stroke();
    const boost = Math.max(0, 1 - (time - pulseAt) / 900);
    const pt = reduced ? 0.5 : (time * (0.0007 + boost * 0.0012)) % 1;
    drawPacketDot(r.ctx, r.W * 0.34 + r.W * 0.34 * pt, r.H * 0.52, 3.2 + boost * 1.5, '#f0db4f', 1);

    drawIsoBox(r.ctx, r.W * 0.78, r.H * 0.56, 26, 16, 16, '#3a4a42', '#1f3b30', '#152921');
    r.ctx.fillStyle = '#7be3b0';
    r.ctx.fillText('HOST', r.W * 0.78, r.H * 0.56 + 34);
    r.ctx.fillStyle = '#cbbba2';
    r.ctx.fillText('service(msg)', r.W * 0.51, r.H * 0.52 - 14);

    if (!reduced) requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}

// 4. FUEL & RESUMABILITY EXHIBIT (shared by Duktape, djs, scriptc, psychoscript, AssemblyScript)
function mountFuelOrSurface(el, kind, { reduced, facts }) {
  const tsBase = facts.fact('memory.base.total');
  const tsIdle = facts.fact('memory.session.idle');
  const t262Done = facts.fact('test262.tinyscript.in-scope.done');
  const t262Of = facts.fact('test262.tinyscript.in-scope.of');
  const t262Pct = facts.fact('test262.tinyscript.in-scope.pct');
  const configs = {
    'duktape-fuel': {
      title: 'Wall-clock abort vs exact resumable fuel',
      leftName: 'Duktape',
      leftMetric: 'ES5.1 · abort',
      rightMetric: 'ES2026 · YIELD',
      leftCaption: 'Timeout callback aborts execution on wall-clock expiry; partial work is lost.',
      rightCaption: 'Exact instruction fuel pauses cleanly on YIELD and resumes on the next call.',
      leftRun: 'RUNNING UNTIL WALL-CLOCK TIMEOUT...',
      leftHit: 'TIMEOUT → ABORT / STATE LOST',
      accent: '#9f82e0',
    },
    'as-compile': {
      title: 'Static TS-subset AOT vs full dynamic JS/TS runtime',
      leftName: 'AssemblyScript',
      leftMetric: 'Static subset',
      rightMetric: `${t262Pct} strict test262`,
      leftCaption: 'Compiles strictly typed AssemblyScript ahead of time; dynamic JS objects and eval cannot run.',
      rightCaption: `Runs full modern JS and TypeScript dynamically in ${tsIdle} idle sessions or standalone .wasm.`,
      leftRun: 'STATIC TYPED WASM ONLY...',
      leftHit: 'DYNAMIC JS / EVAL UNSUPPORTED',
      accent: '#3aa0ff',
    },
    'psychoscript-surface': {
      title: `Subset JS surface vs ${t262Pct} strict test262`,
      leftName: 'Psychoscript',
      leftMetric: 'Subset JS',
      rightMetric: `${t262Done} / ${t262Of}`,
      leftCaption: 'Trades broad ECMAScript coverage for a small embedded runtime.',
      rightCaption: `Passes ${t262Pct} of in-scope strict test262 (ESM, Temporal, Intl) at ${tsIdle} per idle session.`,
      leftRun: 'CONFINED JS SUBSET...',
      leftHit: 'FULL ES2026 FEATURE OUT OF SCOPE',
      accent: '#e06d97',
    },
    'scriptc-runtime': {
      title: 'LLVM 22 AOT vs prepared bytecode & hibernation',
      leftName: 'scriptc',
      leftMetric: 'LLVM 22 AOT',
      rightMetric: `${tsBase} + ${tsIdle}/sess`,
      leftCaption: 'Compiles scripts via LLVM 22 ahead of time without resumable fuel slices or multi-tenant hibernation.',
      rightCaption: `Compiles once to bytecode or .wasm, then multiplexes resumable sessions at ${tsIdle} idle.`,
      leftRun: 'AOT NATIVE EXECUTION...',
      leftHit: 'NO RESUMABLE FUEL OR HIBERNATION',
      accent: '#54bfb3',
    },
  };
  const cfg = configs[kind] || configs['duktape-fuel'];
  const ui = buildShell(el, {
    title: el.dataset.title || cfg.title,
    leftName: cfg.leftName,
    leftCaption: cfg.leftCaption,
    rightCaption: cfg.rightCaption,
    controlsHTML: `<button class="compare-lab__toggle" type="button" aria-pressed="false">Step fuel slice</button>`,
  });
  ui.mL.textContent = cfg.leftMetric;
  ui.mR.textContent = cfg.rightMetric;
  let manualOffset = 0;
  el.querySelector('.compare-lab__toggle').addEventListener('click', () => { manualOffset += 0.25; });

  const frame = (time) => {
    const p = reduced ? 0.65 : ((time * 0.00032 + manualOffset) % 1);

    // Left: single continuous progress bar
    const { ctx, W, H } = prepCanvas(ui.cL);
    drawGrid(ctx, W, H);
    const barW = W - 64;
    const hit = p > 0.72;
    ctx.fillStyle = 'rgba(255,255,255,0.06)';
    ctx.fillRect(32, H * 0.48, barW, 24);
    ctx.fillStyle = hit ? '#e05a5a' : cfg.accent;
    ctx.fillRect(32, H * 0.48, barW * Math.min(p, 0.74), 24);
    ctx.strokeStyle = 'rgba(241,230,210,0.22)';
    ctx.strokeRect(32, H * 0.48, barW, 24);
    ctx.fillStyle = hit ? '#ff9494' : '#cbbba2';
    ctx.font = '700 10.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(hit ? cfg.leftHit : cfg.leftRun, 32, H * 0.48 - 12);

    // Right: metered slices pausing cleanly on YIELD and resuming without losing state
    const r = prepCanvas(ui.cR);
    drawGrid(r.ctx, r.W, r.H);
    const slices = 4;
    const gap = 8;
    const sw = (r.W - 64 - gap * (slices - 1)) / slices;
    const totalFill = p * slices;
    for (let s = 0; s < slices; s++) {
      const sx = 32 + s * (sw + gap);
      const fill = Math.max(0, Math.min(1, totalFill - s));
      r.ctx.fillStyle = 'rgba(255,255,255,0.06)';
      r.ctx.fillRect(sx, r.H * 0.48, sw, 24);
      r.ctx.fillStyle = fill >= 1 ? '#5fae8f' : '#f0db4f';
      r.ctx.fillRect(sx, r.H * 0.48, sw * fill, 24);
      r.ctx.strokeStyle = 'rgba(240,219,79,0.35)';
      r.ctx.strokeRect(sx, r.H * 0.48, sw, 24);
      r.ctx.fillStyle = fill >= 1 ? '#7be3b0' : '#a99b88';
      r.ctx.font = '600 9.5px ui-monospace, monospace';
      r.ctx.textAlign = 'center';
      r.ctx.fillText(fill >= 1 ? 'YIELD ✓' : `SLICE ${s + 1}`, sx + sw * 0.5, r.H * 0.48 + 42);
    }
    r.ctx.fillStyle = '#f0db4f';
    r.ctx.font = '700 10.5px ui-monospace, monospace';
    r.ctx.textAlign = 'left';
    r.ctx.fillText('EXACT FUEL → PAUSE & RESUME', 32, r.H * 0.48 - 12);

    if (!reduced) requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}

export function mountExhibit(el, opts) {
  const facts = loadExhibitFacts(el);
  const fullOpts = { ...opts, facts };
  const kind = el.dataset.exhibit;
  if (kind === 'hermes-heaps') return mountHermes(el, fullOpts);
  if (kind === 'ibex-crossover') return mountIbexCrossover(el, fullOpts);
  if (kind === 'ibex-switching') return mountIbexSwitching(el, fullOpts);
  if (kind === 'ibex-memory') return mountIbexMemory(el, fullOpts);
  if (kind === 'isolates-coldstart') return mountIsolates(el, fullOpts);
  if (kind === 'djs-switching') return mountDjsSwitching(el, fullOpts);
  if (kind === 'djs-active-memory' || kind === 'djs-fuel' || kind === 'djs-density') return mountDjsActiveMemory(el, fullOpts);
  if (kind === 'wasi-boundary') return mountWASIBoundary(el, fullOpts);
  return mountFuelOrSurface(el, kind, fullOpts);
}
