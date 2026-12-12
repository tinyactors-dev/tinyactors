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
  return { fact, mem, rr };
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

// 1b. IBEX DENSITY: 4 MiB generational GC cages (44 GiB VA guard / AgentPool 25 us resets) vs tinyscript shared base + idle realms
function mountIbexDensity(el, { reduced, facts }) {
  const tsBase = facts.fact('memory.base.total');
  const tsIdle = facts.fact('memory.session.idle');
  const tsMem = facts.mem('tinyscript');
  const ui = buildShell(el, {
    title: el.dataset.title || `4 MiB pooled cages vs ${tsIdle} resident realms`,
    leftName: 'Ibex',
    leftCaption: 'Heap::compute_layout floors every VM at 4 MiB (512 KiB nursery + two 2 MiB semi-spaces) with 44 GiB VA guard cages.',
    rightCaption: `One ${tsBase} shared base serves every session at ${tsIdle} idle; idle sessions serialize into your database.`,
    controlsHTML: `
      <div class="ta-seg compare-lab__presets" role="group" aria-label="Ibex isolation mode">
        <button class="compare-lab__preset" type="button" data-mode="resident" aria-pressed="true">1 VM / session</button>
        <button class="compare-lab__preset" type="button" data-mode="pool" aria-pressed="false">AgentPool (8)</button>
      </div>
      <label class="compare-lab__slider-wrap">
        <span>Sessions</span>
        <input class="compare-lab__slider" type="range" min="0" max="100" value="68" aria-label="Number of isolated sessions">
        <span class="compare-lab__count">501</span>
      </label>
      <button class="compare-lab__toggle" type="button" aria-pressed="false">Hibernate idle</button>
    `,
  });

  const slider = el.querySelector('.compare-lab__slider');
  const countEl = el.querySelector('.compare-lab__count');
  const hibBtn = el.querySelector('.compare-lab__toggle');
  const modeBtns = [...el.querySelectorAll('[data-mode]')];
  const state = { n: 501, mode: 'resident', hibernated: false, transitionStart: -10000, storePulse: 0 };

  const sync = () => {
    state.n = Math.max(1, Math.min(10000, Math.round(Math.pow(10, (Number(slider.value) / 100) * 4))));
    countEl.textContent = state.n.toLocaleString();
    if (state.mode === 'pool') {
      ui.mL.textContent = '32.0 MiB pool';
      ui.capL.textContent = `8 thread-pinned 4 MiB worker VMs scrub between requests in ~25 µs via RealmTemplate; ${state.n.toLocaleString()} tenants queue outside RAM instead of staying live.`;
    } else {
      ui.mL.textContent = fmtBytes(state.n * 4096);
      ui.capL.textContent = `${state.n.toLocaleString()} resident VMs at Ibex's 4 MiB heap floor (64 MiB default; hardened VA cages reserve 44 GiB virtual space each).`;
    }
    ui.mR.textContent = state.hibernated ? `${tsBase} (+ 0 B idle)` : fmtBytes(tsMem.baseKiB + state.n * tsMem.idleKiB);
    ui.capR.textContent = state.hibernated
      ? 'Idle sessions serialize out of RAM into your database (0 engine bytes left in memory) and wake back on the next request.'
      : `One ${tsBase} shared base holds ${state.n.toLocaleString()} simultaneous isolated realms at ${tsIdle} idle each, flushing idle state to your database.`;
  };

  slider.addEventListener('input', sync);
  modeBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.mode = btn.dataset.mode;
      modeBtns.forEach((b) => b.setAttribute('aria-pressed', String(b === btn)));
      sync();
    });
  });
  hibBtn.addEventListener('click', () => {
    state.hibernated = !state.hibernated;
    state.transitionStart = performance.now();
    hibBtn.setAttribute('aria-pressed', String(state.hibernated));
    hibBtn.textContent = state.hibernated ? 'Wake sessions' : 'Hibernate idle';
    sync();
  });
  sync();

  const frame = (time) => {
    const { ctx, W, H } = prepCanvas(ui.cL);
    drawGrid(ctx, W, H);

    if (state.mode === 'pool') {
      // AgentPool: 8 fixed 4 MiB worker cages + ~25 us RealmTemplate reset sweep + queued tenant packets
      const workers = 8;
      const cols = 4;
      const activeIdx = reduced ? 2 : Math.floor((time * 0.0022) % workers);
      const resetPhase = reduced ? 0.55 : ((time * 0.0022) % 1);

      // Left tenant queue column (scales cleanly for narrow mobile widths)
      const compact = W < 380;
      const qX = compact ? 10 : 14;
      const qW = compact ? 54 : 68;
      const qCenter = qX + qW * 0.5;
      ctx.fillStyle = 'rgba(110, 116, 245, 0.12)';
      ctx.strokeStyle = 'rgba(155, 160, 255, 0.35)';
      ctx.lineWidth = 1;
      ctx.fillRect(qX, 34, qW, H - 56);
      ctx.strokeRect(qX, 34, qW, H - 56);
      ctx.fillStyle = '#c5c9ff';
      ctx.font = compact ? '700 7.5px ui-monospace, monospace' : '700 8.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText('TENANT', qCenter, 50);
      ctx.fillText('QUEUE', qCenter, 62);
      ctx.fillStyle = '#faf6ee';
      ctx.font = compact ? '700 10.5px ui-monospace, monospace' : '700 12px ui-monospace, monospace';
      ctx.fillText(state.n.toLocaleString(), qCenter, 88);
      ctx.fillStyle = '#a99b88';
      ctx.font = '600 8px ui-monospace, monospace';
      ctx.fillText('waiting', qCenter, 102);

      // Small queued dots inside the queue box
      const qDots = Math.min(18, Math.max(3, Math.round(Math.log10(state.n + 1) * 5)));
      const qDotStep = compact ? 16 : 22;
      const qDotStart = qCenter - qDotStep;
      for (let q = 0; q < qDots; q++) {
        const qx = qDotStart + (q % 3) * qDotStep;
        const qy = 118 + Math.floor(q / 3) * 12;
        if (qy < H - 30) {
          ctx.fillStyle = q === 0 ? '#f0db4f' : 'rgba(155, 160, 255, 0.55)';
          ctx.beginPath();
          ctx.arc(qx, qy, 2.2, 0, Math.PI * 2);
          ctx.fill();
        }
      }

      // 8 worker cages in a 4x2 grid on the right, guaranteed to fit inside W
      const boxW = compact ? 15 : 22;
      const boxH = compact ? 9 : 13;
      const boxD = compact ? 9 : 12;
      const startX = qX + qW + boxW + (compact ? 18 : 30);
      const endX = W - boxW - (compact ? 14 : 22);
      const stepX = Math.max(boxW * 2 + 8, (endX - startX) / (cols - 1));
      for (let i = 0; i < workers; i++) {
        const col = i % cols;
        const row = Math.floor(i / cols);
        const cx = startX + col * stepX;
        const cy = row === 0 ? H * 0.42 : H * 0.74;
        const resetting = i === activeIdx;
        const topC = resetting ? '#a8adff' : '#6e74f5';
        const leftC = resetting ? '#6e74f5' : '#4a4fb8';
        const rightC = resetting ? '#474cb3' : '#2f3380';
        drawIsoBox(ctx, cx, cy, boxW, boxH, boxD, topC, leftC, rightC);
        ctx.fillStyle = resetting ? '#ffffff' : 'rgba(203, 187, 162, 0.78)';
        ctx.font = compact ? '600 7px ui-monospace, monospace' : '600 8px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText(resetting ? (compact ? '~25µs' : 'RESET ~25µs') : (compact ? `W${i + 1}` : `W${i + 1} · 4M`), cx, cy + boxH + 9);

        if (resetting) {
          const [px, py] = quadBezier([qX + qW, 86], [qX + qW + 18, cy - 26], [cx - boxW + 2, cy - 4], easeInOut(resetPhase));
          drawPacketDot(ctx, px, py, 2.6, '#9ba0ff', 1);
        }
      }

      ctx.fillStyle = '#a8adff';
      ctx.font = '700 9.5px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText('AGENTPOOL (8 WORKERS) · REALMTEMPLATE RESET', 14, 16);
    } else {
      // Resident mode: 4 MiB generational cages (512 KiB nursery cap + 2x2 MiB semi-spaces) inside 44 GiB VA guard rails
      const cageCount = Math.min(9, Math.max(1, Math.round(Math.log2(state.n + 1) * 0.95)));
      const cols = cageCount >= 7 ? 3 : cageCount >= 2 ? 2 : 1;
      const pulse = reduced ? 0.5 : (Math.sin(time * 0.0024) + 1) * 0.5;

      for (let i = 0; i < cageCount; i++) {
        const col = i % cols;
        const layer = Math.floor(i / cols);
        const cx = W * 0.5 + (col - (cols - 1) / 2) * (cols === 3 ? 112 : 136);
        const cy = H * 0.76 - layer * 30;

        // 44 GiB VA guard perimeter box on bottom layer
        if (layer === 0) {
          ctx.strokeStyle = `rgba(155, 160, 255, ${0.22 + pulse * 0.14})`;
          ctx.lineWidth = 1;
          ctx.setLineDash([4, 3]);
          ctx.strokeRect(cx - 46, cy - 48, 92, 76);
          ctx.setLineDash([]);
        }

        // Old semi-spaces (2 x 2 MiB)
        drawIsoBox(ctx, cx, cy, 34, 19, 13, '#6e74f5', '#4a4fb8', '#2e3282');
        // 512 KiB nursery cap on top
        drawIsoBox(ctx, cx, cy - 13, 30, 16, 6, '#b4b8ff', '#7b81ff', '#5358c9');

        if (layer === 0) {
          ctx.fillStyle = 'rgba(203, 187, 162, 0.78)';
          ctx.font = '600 8.5px ui-monospace, monospace';
          ctx.textAlign = 'center';
          ctx.fillText('4 MiB · 44G VA', cx, cy + 38);
        }
      }

      ctx.fillStyle = '#a8adff';
      ctx.font = '700 9.5px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText('4 MiB HEAP FLOOR (512K NURSERY + 2×2M OLD)', 14, 16);
    }

    const r = prepCanvas(ui.cR);
    drawGrid(r.ctx, r.W, r.H);
    drawTinyscriptRealms(r.ctx, r.W, r.H, state, time, reduced, tsBase);

    if (!reduced) requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}

// 1c. IBEX SUSPENSION: Quiescent-only IBS0 snapshots (Err(NotQuiescent) / ReplayBundle) vs tinyscript YIELD fuel + mid-run offload
function mountIbexSuspension(el, { reduced, facts }) {
  const tsIdle = facts.fact('memory.session.idle');
  const ui = buildShell(el, {
    title: el.dataset.title || 'Quiescent IBS0 snapshots vs resumable fuel and offload',
    leftName: 'Ibex',
    leftCaption: 'IBS0 snapshots and Checkpoint fork succeed only when frames, microtasks, timers and promises are empty.',
    rightCaption: `Idle realms save as upgrade-safe CBOR values (${tsIdle} in RAM, 0 B hibernated); paused calls offload live stacks cleanly.`,
    controlsHTML: `
      <div class="ta-seg compare-lab__presets compare-lab__presets--3" role="group" aria-label="Execution point">
        <button class="compare-lab__preset" type="button" data-phase="idle" aria-pressed="true">Idle (quiescent)</button>
        <button class="compare-lab__preset" type="button" data-phase="loop" aria-pressed="false">Mid-loop (fuel)</button>
        <button class="compare-lab__preset" type="button" data-phase="await" aria-pressed="false">Awaiting tool</button>
      </div>
      <button class="compare-lab__toggle" type="button" aria-pressed="false">Capture snapshot</button>
    `,
  });

  const phaseBtns = [...el.querySelectorAll('[data-phase]')];
  const snapBtn = el.querySelector('.compare-lab__toggle');
  const state = { phase: 'idle', snapStart: -10000 };

  const sync = () => {
    if (state.phase === 'idle') {
      ui.mL.textContent = 'IBS0 ✓ · fork OK';
      ui.mR.textContent = 'CBOR values ✓';
      ui.capL.textContent = 'VM is quiescent (0 frames, 0 pending promises): IBS0 snapshot and Checkpoint fork succeed in microseconds.';
      ui.capR.textContent = `Idle session (${tsIdle} RAM) serializes globals to upgrade-safe CBOR values and drops to 0 B RAM between calls.`;
    } else if (state.phase === 'loop') {
      ui.mL.textContent = 'Err(NotQuiescent)';
      ui.mR.textContent = 'YIELD + offload ✓';
      ui.capL.textContent = 'Hitting fuel returns OutOfFuel and aborts; calling IBS0 snapshot with active frames returns Err(NotQuiescent) and falls back to ReplayBundle.';
      ui.capR.textContent = 'Exact fuel pauses on YIELD with bytecode PC intact; ta_tinyscript_session_offload saves the paused stack and resumes on the next slice.';
    } else {
      ui.mL.textContent = 'Err(NotQuiescent)';
      ui.mR.textContent = 'EFFECT + offload ✓';
      ui.capL.textContent = 'Pending promise blocks IBS0 snapshot (mid-frame durable suspension is deferred); restarts replay events from ReplayBundle.';
      ui.capR.textContent = 'Session pauses on a CBOR EFFECT frame while awaiting the tool, offloads to 0 B RAM and reloads when the host reply arrives.';
    }
  };

  phaseBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.phase = btn.dataset.phase;
      state.snapStart = performance.now();
      phaseBtns.forEach((b) => b.setAttribute('aria-pressed', String(b === btn)));
      sync();
    });
  });
  snapBtn.addEventListener('click', () => {
    state.snapStart = performance.now();
  });
  sync();

  const drawBox = (ctx, x, y, w, h, title, lines, border, accent) => {
    ctx.fillStyle = 'rgba(255, 255, 255, 0.04)';
    ctx.strokeStyle = border;
    ctx.lineWidth = 1.2;
    ctx.fillRect(x, y, w, h);
    ctx.strokeRect(x, y, w, h);
    ctx.fillStyle = accent;
    ctx.font = '700 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(title, x + 8, y + 15);
    ctx.fillStyle = '#e8dcc8';
    ctx.font = '600 9.5px ui-monospace, monospace';
    lines.forEach((line, idx) => {
      ctx.fillText(line, x + 8, y + 32 + idx * 14);
    });
  };

  const frame = (time) => {
    const cycle = reduced ? 0.65 : (state.snapStart > 0 && time - state.snapStart < 1400
      ? (time - state.snapStart) / 1400
      : ((time * 0.00045) % 1));

    // Left canvas: Ibex VM state -> IBS0 snapshot gate
    const { ctx, W, H } = prepCanvas(ui.cL);
    drawGrid(ctx, W, H);
    const leftW = Math.min(176, W * 0.44);
    const rightW = Math.min(162, W * 0.4);
    const rx = W - rightW - 16;
    const midX = (16 + leftW + rx) * 0.5;
    const quiescent = state.phase === 'idle';

    const leftLines = state.phase === 'idle'
      ? ['Frames:   0 (empty)', 'Promises: 0 pending', 'Fuel:     ready']
      : state.phase === 'loop'
        ? ['Frame: priceOrder()', 'PC: 0x1A4 (active)', 'Fuel: OutOfFuel ✕']
        : ['Frame: await tool()', 'Promise: PENDING', 'Timers:  waiting'];

    drawBox(
      ctx, 16, 36, leftW, 74,
      'IBEX VM STATE',
      leftLines,
      quiescent ? 'rgba(155, 160, 255, 0.5)' : 'rgba(232, 108, 108, 0.6)',
      quiescent ? '#a8adff' : '#ff9494',
    );

    const outLines = quiescent
      ? ['IBS0 bytes written', 'Checkpoint / fork', 'OK (~20 µs reset)']
      : ['Err(NotQuiescent)', 'Stack not saved', 'Use ReplayBundle'];

    drawBox(
      ctx, rx, 36, rightW, 74,
      quiescent ? 'IBS0 SNAPSHOT ✓' : 'SNAPSHOT REFUSED ✕',
      outLines,
      quiescent ? 'rgba(123, 227, 176, 0.55)' : 'rgba(232, 108, 108, 0.65)',
      quiescent ? '#7be3b0' : '#ff9494',
    );

    // Arrow / bounce packet
    ctx.strokeStyle = quiescent ? 'rgba(123, 227, 176, 0.45)' : 'rgba(232, 108, 108, 0.45)';
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    ctx.moveTo(16 + leftW + 4, 73);
    ctx.lineTo(rx - 4, 73);
    ctx.stroke();

    if (quiescent) {
      const px = 16 + leftW + 8 + easeInOut(cycle) * Math.max(10, rx - (16 + leftW) - 16);
      drawPacketDot(ctx, px, 73, 3.0, '#7be3b0', 1);
    } else {
      const gateX = midX;
      const bounced = cycle > 0.5;
      const t = bounced ? 1 - (cycle - 0.5) * 2 : cycle * 2;
      const px = 16 + leftW + 8 + easeInOut(t) * Math.max(8, gateX - (16 + leftW) - 10);
      drawPacketDot(ctx, px, 73, 3.0, '#ff7b7b', 1);
      ctx.strokeStyle = '#ff7b7b';
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(gateX - 5, 65); ctx.lineTo(gateX + 5, 81);
      ctx.moveTo(gateX + 5, 65); ctx.lineTo(gateX - 5, 81);
      ctx.stroke();
    }

    // Bottom status bar showing durability path
    ctx.fillStyle = quiescent ? 'rgba(123, 227, 176, 0.1)' : 'rgba(232, 108, 108, 0.1)';
    ctx.strokeStyle = quiescent ? 'rgba(123, 227, 176, 0.35)' : 'rgba(232, 108, 108, 0.35)';
    ctx.fillRect(16, 132, W - 32, 62);
    ctx.strokeRect(16, 132, W - 32, 62);
    ctx.fillStyle = quiescent ? '#7be3b0' : '#ff9494';
    ctx.font = '700 9px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(quiescent ? 'DURABILITY PATH: QUIESCENT IBS0 SNAPSHOT' : 'DURABILITY PATH: REPLAYBUNDLE EVENT LOG', 26, 150);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 9px ui-monospace, monospace';
    ctx.fillText(
      quiescent
        ? 'Empty stack lets Ibex serialize heap directly for fast fork/reset.'
        : 'Must re-execute deterministic events from turn 0 after restart.',
      26, 172,
    );

    ctx.fillStyle = '#a8adff';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.fillText(quiescent ? 'IBEX · QUIESCENT CHECKPOINT' : 'IBEX · MID-FRAME SUSPEND DEFERRED', 14, 16);

    // Right canvas: tinyscript session -> CBOR values (idle) or session_offload (mid-loop / await)
    const r = prepCanvas(ui.cR);
    drawGrid(r.ctx, r.W, r.H);
    const rLeftW = Math.min(176, r.W * 0.44);
    const rRightW = Math.min(162, r.W * 0.4);
    const rRx = r.W - rRightW - 16;

    const tsLines = state.phase === 'idle'
      ? [`Idle realm: ${tsIdle}`, 'Frames: 0 (quiescent)', 'Shared base: static']
      : state.phase === 'loop'
        ? ['Frame: priceOrder()', 'PC: 0x1A4 (paused)', 'Fuel: YIELD ✓']
        : ['Frame: await tool()', 'CBOR: EFFECT req #7', 'Status: suspended'];

    drawBox(
      r.ctx, 16, 36, rLeftW, 74,
      'TINYSCRIPT SESSION',
      tsLines,
      'rgba(240, 219, 79, 0.55)',
      '#f0db4f',
    );

    const tsOutTitle = state.phase === 'idle' ? 'CBOR VALUES ✓' : 'SESSION OFFLOAD ✓';
    const tsOutLines = state.phase === 'idle'
      ? ['Pure CBOR globals', '0 B RAM when idle', 'Upgrade-safe format']
      : state.phase === 'loop'
        ? ['Stack + regs saved', '0 B RAM while paused', 'Resume at PC 0x1A4']
        : ['Async frame saved', '0 B RAM while waiting', 'Deliver CBOR reply'];

    drawBox(
      r.ctx, rRx, 36, rRightW, 74,
      tsOutTitle,
      tsOutLines,
      'rgba(123, 227, 176, 0.6)',
      '#7be3b0',
    );

    r.ctx.strokeStyle = 'rgba(240, 219, 79, 0.55)';
    r.ctx.lineWidth = 1.5;
    r.ctx.beginPath();
    r.ctx.moveTo(16 + rLeftW + 4, 73);
    r.ctx.lineTo(rRx - 4, 73);
    r.ctx.stroke();

    const rPx = 16 + rLeftW + 8 + easeInOut(cycle) * Math.max(10, rRx - (16 + rLeftW) - 16);
    drawPacketDot(r.ctx, rPx, 73, 3.0, '#f0db4f', 1);

    r.ctx.fillStyle = 'rgba(240, 219, 79, 0.08)';
    r.ctx.strokeStyle = 'rgba(240, 219, 79, 0.35)';
    r.ctx.fillRect(16, 132, r.W - 32, 62);
    r.ctx.strokeRect(16, 132, r.W - 32, 62);
    r.ctx.fillStyle = '#f0db4f';
    r.ctx.font = '700 9px ui-monospace, monospace';
    r.ctx.textAlign = 'left';
    r.ctx.fillText(
      state.phase === 'idle'
        ? 'HIBERNATION: UPGRADE-SAFE CBOR SNAPSHOT'
        : 'RESUME: DIRECT RELOAD AT SAVED INSTRUCTION',
      26, 150,
    );
    r.ctx.fillStyle = '#cbbba2';
    r.ctx.font = '600 9px ui-monospace, monospace';
    r.ctx.fillText(
      state.phase === 'idle'
        ? 'Globals reload across code upgrades with zero engine RAM held.'
        : 'No event-log replay needed; reload blob and pass next fuel/reply.',
      26, 172,
    );

    r.ctx.fillStyle = '#f0db4f';
    r.ctx.font = '700 9.5px ui-monospace, monospace';
    r.ctx.fillText('TINYSCRIPT · RESUMABLE FUEL & OFFLOAD', 14, 16);

    if (!reduced) requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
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

// 2c. DJS: Pure switching-speed obelisk + interactive slow-motion zoom cutaway
// 100% XML-driven from examples/round-robin/results.xml (eventsPerSec).
// Overview: two rings rotating at the exact measured 8.3x speed ratio.
// Clicking either ring (or the zoom buttons) smoothly zooms the SAME canvas into a
// slow-motion cutaway of one single session swap on the exact same 0..28 us clock.
function mountDjsSwitching(el, { reduced, facts }) {
  const tsRR = facts.rr('tinyscript');
  const djsRR = facts.rr('djs');
  const tsUs = 1e6 / tsRR.eventsPerSec;
  const djsUs = 1e6 / djsRR.eventsPerSec;
  const speedRatio = tsRR.eventsPerSec / djsRR.eventsPerSec;

  const title = el.dataset.title || 'Session switching speed: tinyscript vs djs';
  el.innerHTML = `
    <div class="compare-lab__bar">
      <div class="compare-lab__title"><strong>${title}</strong></div>
      <div class="compare-lab__controls">
        <div class="ta-seg compare-lab__presets compare-lab__presets--3" role="group" aria-label="Camera view">
          <button type="button" class="compare-lab__preset" data-view="overview" aria-pressed="true">Overview</button>
          <button type="button" class="compare-lab__preset" data-view="tinyscript" aria-pressed="false">tinyscript</button>
          <button type="button" class="compare-lab__preset" data-view="djs" aria-pressed="false">djs</button>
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
      <div class="compare-lab__stat compare-lab__stat--djs">
        <span class="compare-lab__stat-lbl">djs switch</span>
        <strong class="compare-lab__stat-val">${djsUs.toFixed(1)} µs / event</strong>
        <span class="compare-lab__stat-sub">${Math.round(djsRR.eventsPerSec).toLocaleString()} events/s · <span data-ticks="djs">0 turns</span></span>
      </div>
      <div class="compare-lab__stat compare-lab__stat--verdict">
        <span class="compare-lab__stat-lbl">Rotation speed</span>
        <strong class="compare-lab__stat-val" data-tone="ts">tinyscript (${speedRatio.toFixed(1)}× faster)</strong>
        <span class="compare-lab__stat-sub" data-view-hint>Click either ring to zoom in</span>
      </div>
    </div>
    <div class="compare-lab__chart-wrap">
      <canvas class="compare-lab__canvas compare-lab__canvas--obelisk" aria-label="Interactive 3D obelisk comparing tinyscript and djs session switching speed; click either ring to zoom in on a slow-motion swap"></canvas>
    </div>
    <p class="compare-lab__foot-note" data-foot-note>
      Each cube is one user's isolated script waiting for its turn. Every time a cube crosses the diamond in front, the runtime swaps it in, runs one event and moves to the next. Click either ring to zoom in and watch one swap in slow motion.
    </p>
  `;

  const canvas = el.querySelector('canvas');
  const toggleBtn = el.querySelector('.compare-lab__toggle');
  const viewBtns = [...el.querySelectorAll('[data-view]')];
  const tsTicksEl = el.querySelector('[data-ticks="ts"]');
  const djsTicksEl = el.querySelector('[data-ticks="djs"]');
  const hintEl = el.querySelector('[data-view-hint]');
  const footEl = el.querySelector('[data-foot-note]');

  const footNotes = {
    overview: 'Each cube is one user\'s isolated script waiting for its turn. Every time a cube crosses the diamond in front, the runtime swaps it in, runs one event and moves to the next. Click either ring to zoom in and watch one swap in slow motion.',
    tinyscript: `Slow motion (shared 0–${djsUs.toFixed(0)} µs clock): tinyscript keeps one shared engine and compiled bytecode hot in the same process. Swapping sessions only moves a heap pointer, finishing one event in ${tsUs.toFixed(2)} µs.`,
    djs: `Slow motion (shared 0–${djsUs.toFixed(0)} µs clock): every djs session is its own separate WebAssembly VM. Each turn crosses the JS-to-WebAssembly boundary, settles the event in linear memory, interprets inside WASM and yields back in ${djsUs.toFixed(1)} µs.`,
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
      omega: 2.65,
      angle: 0.25,
      angleAccum: 0,
      gateFlash: 0,
      ticks: 0,
      el: tsTicksEl,
    },
    {
      id: 'djs',
      label: `djs · ${djsUs.toFixed(1)} µs`,
      stroke: '#e89d6b',
      top: '#ffcaa4',
      left: '#cf6e38',
      right: '#8f4219',
      gate: '#e89d6b',
      text: '#f2b891',
      radiusScale: 1.0,
      boxes: 14,
      yFrac: 0.67,
      omega: 2.65 / speedRatio,
      angle: 0.25,
      angleAccum: 0,
      gateFlash: 0,
      ticks: 0,
      el: djsTicksEl,
    },
  ];

  let playing = !reduced;
  let lastT = 0;
  let viewMode = 'overview'; // 'overview' | 'tinyscript' | 'djs'
  let activeZoomTarget = 'tinyscript';
  let zoomProgress = 0; // 0 = overview, 1 = zoomed cutaway
  let hoveredRing = null;
  let slowClockUs = 0; // shared 0..djsUs slow-mo clock (1 us = 115 ms real time)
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
      : `Slow-mo swap · click canvas to zoom out`;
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
    } else {
      if (pointInBox(x, y, switchBtnBox)) {
        setView(activeZoomTarget === 'tinyscript' ? 'djs' : 'tinyscript');
      } else {
        setView('overview');
      }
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
    const cycleUs = djsUs + 4.5; // shared clock: 0..28 us + brief pause before repeat
    const tUs = reduced ? (isTs ? tsUs * 0.75 : djsUs * 0.62) : (slowClockUs % cycleUs);
    const engineDur = isTs ? tsUs : djsUs;
    const stageP = Math.min(1, tUs / engineDur);
    const finished = tUs >= engineDur;

    ctx.save();
    ctx.globalAlpha = alpha;

    // Top HUD buttons inside canvas: Back to overview + Switch engine
    ctx.font = '700 9.5px ui-monospace, monospace';
    const backLbl = '← Overview';
    const switchLbl = isTs ? 'Inspect djs →' : 'Inspect tinyscript →';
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
    drawCanvasBtn(switchBtnBox, switchLbl, isTs ? 'rgba(232, 157, 107, 0.65)' : 'rgba(240, 219, 79, 0.65)', isTs ? '#f2b891' : '#f0db4f');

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

      // Session track below: #41 slides left, #42 slides into gate
      const trackY = 196;
      const slideP = phaseIdx === 0
        ? easeInOut(stageP / 0.28)
        : 1;
      const span = compact ? 112 : 168;
      const x41 = cx - slideP * span;
      const x42 = cx + (1 - slideP) * span;
      const x43 = cx + (2 - slideP) * span;

      // Subtle track rail
      ctx.strokeStyle = 'rgba(240, 219, 79, 0.14)';
      ctx.setLineDash([4, 4]);
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(28, trackY);
      ctx.lineTo(W - 28, trackY);
      ctx.stroke();
      ctx.setLineDash([]);

      // Draw session heap cards (#41 leaving, #42 active, #43 waiting)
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

      // Pointer tether from shared engine down to active heap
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

      // Step pill caption with clean dark backing so vertical tether never cuts through text
      const stepLabels = compact
        ? [
          '1. DETACH #41 (pointer)',
          '2. ATTACH #42 (zero copy)',
          finished ? `DONE in ${tsUs.toFixed(2)} µs` : '3. RUN EVENT IN C11',
        ]
        : [
          '1. DETACH #41 · unhook heap pointer (zero copy)',
          '2. ATTACH #42 · point shared engine at #42 heap',
          finished ? `DONE in ${tsUs.toFixed(2)} µs · waiting for djs clock (${djsUs.toFixed(0)} µs)` : '3. RUN EVENT · execute bytecode directly in C11',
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
      // DJS CUTAWAY: JS Host above + dashed JS <-> WASM boundary + separate standalone WASM VMs below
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
      ctx.fillText('JS HOST (Node.js / V8)', cx, hostY + 1);

      // Dashed JS <-> WASM boundary wall line (drawn behind crossing line; label pill drawn on top)
      const wallY = 126;
      ctx.save();
      ctx.setLineDash([6, 4]);
      ctx.strokeStyle = 'rgba(232, 157, 107, 0.65)';
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.moveTo(26, wallY);
      ctx.lineTo(W - 26, wallY);
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.restore();

      // Separate standalone WASM VM cards below the boundary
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
        ctx.fillStyle = active ? 'rgba(232, 157, 107, 0.14)' : 'rgba(232, 157, 107, 0.05)';
        ctx.strokeStyle = active ? '#e89d6b' : 'rgba(232, 157, 107, 0.35)';
        ctx.lineWidth = active ? 1.6 : 1;
        ctx.beginPath();
        ctx.roundRect(x - bw2 / 2, vmY - bh2 / 2, bw2, bh2, 7);
        ctx.fill();
        ctx.stroke();
        ctx.fillStyle = '#f2b891';
        ctx.font = '700 9.5px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText(label, x, vmY - 10);
        ctx.fillStyle = '#cbbba2';
        ctx.font = '500 8.5px ui-monospace, monospace';
        ctx.fillText('Own WASM VM + linear mem', x, vmY + 5);
        ctx.fillText('Own interpreter + heap', x, vmY + 18);
        ctx.restore();
      };
      drawSandboxVM(x41, 'WASM Sandbox #41', false);
      drawSandboxVM(x42, 'WASM Sandbox #42', true);

      // Crossing packets across JS <-> WASM boundary (drawn behind wall & step pills)
      if (phaseIdx === 1) {
        const p = easeInOut((stageP - 0.28) / 0.34);
        ctx.strokeStyle = 'rgba(232, 157, 107, 0.6)';
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(cx, hostY + hostH / 2 + 2);
        ctx.lineTo(cx, vmY - 28);
        ctx.stroke();
        const py = (hostY + hostH / 2 + 2) + (vmY - 28 - (hostY + hostH / 2 + 2)) * p;
        drawPacketDot(ctx, cx, py, 4.0, '#e89d6b', 1);
      } else if (phaseIdx === 2) {
        const p = Math.min(1, (stageP - 0.62) / 0.38);
        ctx.strokeStyle = 'rgba(242, 184, 145, 0.6)';
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(cx, vmY - 28);
        ctx.lineTo(cx, hostY + hostH / 2 + 2);
        ctx.stroke();
        const py = (vmY - 28) - (vmY - 28 - (hostY + hostH / 2 + 2)) * p;
        drawPacketDot(ctx, cx, py, 4.0, '#f2b891', 1);
      }

      // Boundary pill on top of crossing line so text stays crisp
      const wallLbl = 'JS ↔ WEBASSEMBLY BOUNDARY';
      ctx.font = '700 9px ui-monospace, monospace';
      const wlw = ctx.measureText(wallLbl).width + 14;
      ctx.fillStyle = 'rgba(24, 18, 13, 0.96)';
      ctx.beginPath();
      ctx.roundRect(cx - wlw / 2, wallY - 8, wlw, 16, 4);
      ctx.fill();
      ctx.fillStyle = '#f2b891';
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(wallLbl, cx, wallY + 0.5);

      const stepLabels = compact
        ? [
          '1. LEAVE WASM #41',
          '2. CROSS JS ↔ WASM → #42',
          finished ? `DONE in ${djsUs.toFixed(1)} µs (${speedRatio.toFixed(1)}× slower)` : '3. RUN IN WASM & YIELD',
        ]
        : [
          '1. LEAVE WASM #41 · async yield back to JS host',
          '2. CROSS BOUNDARY → #42 · settle value & enter WASM',
          finished ? `DONE in ${djsUs.toFixed(1)} µs (${speedRatio.toFixed(1)}× slower)` : '3. INTERPRET & YIELD · run in WASM, return to JS host',
        ];
      const lbl = stepLabels[phaseIdx];
      ctx.font = compact ? '700 9px ui-monospace, monospace' : '700 10px ui-monospace, monospace';
      const lw = ctx.measureText(lbl).width + 16;
      ctx.fillStyle = 'rgba(20, 15, 11, 0.94)';
      ctx.beginPath();
      ctx.roundRect(cx - lw / 2, 142, lw, 19, 4);
      ctx.fill();
      ctx.fillStyle = '#f2b891';
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(lbl, cx, 152);
    }

    // Shared 0..28 us slow-motion time bar at bottom of canvas
    const barL = compact ? 22 : 68;
    const barW = W - barL * 2;
    const barY = H - 36;
    const barH = 8;
    const clockFrac = Math.min(1, tUs / djsUs);
    const doneFrac = Math.min(1, engineDur / djsUs);

    ctx.fillStyle = 'rgba(255, 255, 255, 0.08)';
    ctx.beginPath();
    ctx.roundRect(barL, barY, barW, barH, 4);
    ctx.fill();

    // Fill up to min(clock, engineDur)
    const fillFrac = Math.min(clockFrac, doneFrac);
    ctx.fillStyle = isTs ? '#4ad695' : '#e89d6b';
    ctx.beginPath();
    ctx.roundRect(barL, barY, Math.max(4, barW * fillFrac), barH, 4);
    ctx.fill();

    // Marker tick at 3.38 us on BOTH views so scale comparison is undeniable!
    const tsMarkX = barL + barW * (tsUs / djsUs);
    ctx.strokeStyle = '#f0db4f';
    ctx.lineWidth = 1.4;
    ctx.beginPath();
    ctx.moveTo(tsMarkX, barY - 4);
    ctx.lineTo(tsMarkX, barY + barH + 4);
    ctx.stroke();

    // Clock playhead needle
    const headX = barL + barW * clockFrac;
    ctx.fillStyle = '#faf6ee';
    ctx.beginPath();
    ctx.arc(headX, barY + barH / 2, 4, 0, Math.PI * 2);
    ctx.fill();

    ctx.font = '600 9px ui-monospace, monospace';
    ctx.fillStyle = '#a99b88';
    ctx.textAlign = 'left';
    ctx.fillText('0 µs', barL, barY + 21);
    ctx.fillStyle = '#f0db4f';
    ctx.textAlign = 'center';
    ctx.fillText(`tinyscript ${tsUs.toFixed(2)} µs`, Math.max(barL + 58, tsMarkX), barY - 8);
    ctx.fillStyle = '#f2b891';
    ctx.textAlign = 'right';
    ctx.fillText(`djs ${djsUs.toFixed(1)} µs`, barL + barW, barY + 21);

    ctx.restore();
  };

  const frame = (time) => {
    const dt = lastT ? Math.min(0.05, Math.max(0, (time - lastT) / 1000)) : 0.016;
    lastT = time;

    // Smooth camera zoom tween between 0 (overview) and 1 (slow-mo cutaway)
    const zoomTarget = viewMode === 'overview' ? 0 : 1;
    if (reduced) {
      zoomProgress = zoomTarget;
    } else {
      zoomProgress += (zoomTarget - zoomProgress) * Math.min(1, dt * 8.5);
      if (Math.abs(zoomProgress - zoomTarget) < 0.004) zoomProgress = zoomTarget;
    }

    if (playing && zoomProgress > 0.1) {
      // 1 microsecond = 115 ms in slow motion -> 3.38 us takes ~0.39s, 28.0 us takes ~3.22s
      slowClockUs += dt / 0.115;
    }

    const { ctx, W, H } = prepCanvas(canvas);
    drawGrid(ctx, W, H);

    const compact = W < 470;
    const cx = W * 0.5;
    const yPeak = 18;
    const yBase = H - 30;
    const baseR = Math.min(W * (compact ? 0.37 : 0.28), 210);

    // Advance ring rotation and gate turn counts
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

    // Draw overview obelisk (zooming toward clicked ring's front gate as zoomProgress -> 1)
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

      // PASS 1: Back arcs + back cubes behind obelisk
      for (const f of computed) {
        const isHov = hoveredRing === f.r.id;
        drawRingArc(ctx, cx, f.cy, f.rx, f.ry, Math.PI, Math.PI * 2, f.r.stroke, isHov ? 2.4 : (f.r.id === 'tinyscript' ? 1.8 : 1.3), isHov ? 0.55 : 0.34);
        for (const b of f.backBoxes) {
          drawCube3D(ctx, b.x, b.y, b.size, f.r.top, f.r.left, f.r.right, b.alpha * 0.72, false);
        }
      }

      // PASS 2: Central 3D obelisk
      drawStoneObelisk(
        ctx,
        cx,
        yBase,
        yPeak,
        compact ? 18 : 22,
        compact ? 9 : 11,
        computed.map((f) => ({ y: f.cy, color: f.r.stroke, isOurs: f.r.id === 'tinyscript' })),
      );

      // Front execution gate axis
      ctx.save();
      ctx.setLineDash([2, 4]);
      ctx.strokeStyle = 'rgba(240, 219, 79, 0.22)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(cx, yPeak + 34);
      ctx.lineTo(cx, yBase + 6);
      ctx.stroke();
      ctx.restore();

      // PASS 3: Front arcs, front cubes, glowing gate diamonds, and clickable pills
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

    // Draw slow-motion single-swap cutaway as zoomProgress rises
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
  if (kind === 'ibex-density') return mountIbexDensity(el, fullOpts);
  if (kind === 'ibex-suspension') return mountIbexSuspension(el, fullOpts);
  if (kind === 'isolates-coldstart') return mountIsolates(el, fullOpts);
  if (kind === 'djs-switching') return mountDjsSwitching(el, fullOpts);
  if (kind === 'djs-active-memory' || kind === 'djs-fuel' || kind === 'djs-density') return mountDjsActiveMemory(el, fullOpts);
  if (kind === 'wasi-boundary') return mountWASIBoundary(el, fullOpts);
  return mountFuelOrSurface(el, kind, fullOpts);
}
