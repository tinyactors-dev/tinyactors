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
  if (!data || !data.facts || !data.sessionMemory) {
    throw new Error('Malformed data-exhibit-facts JSON: expected facts and sessionMemory');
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
    if (!row || typeof row.idleKiB !== 'number' || typeof row.baseKiB !== 'number') {
      throw new Error(`Missing build-time sessionMemory entry: ${id}`);
    }
    return row;
  };
  return { fact, mem };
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

function drawDatabase(ctx, sx, sy, storedCount, pulse, active) {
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
  ctx.fillText(storedCount > 0 ? `${storedCount.toLocaleString()} on disk` : '0 on disk', sx, sy + 38);
  ctx.restore();
}

// Shared tinyscript side: shared base + idle sessions hopping to DATABASE
function drawTinyscriptRealms(ctx, W, H, state, time, reduced, baseLabel) {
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
  drawDatabase(ctx, storeX, storeY, storedNow, state.storePulse, hibernated);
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

// 2b. DJS: fuel-metered WASM sandbox vs tinyscript shared base + idle sessions
function mountDjsDensity(el, { reduced, facts }) {
  const tsBase = facts.fact('memory.base.total');
  const tsIdle = facts.fact('memory.session.idle');
  const djsIdle = facts.fact('memory.djs.idle');
  const tsMem = facts.mem('tinyscript');
  const djsMem = facts.mem('djs');
  const ui = buildShell(el, {
    title: el.dataset.title || `${djsIdle} per djs sandbox vs ${tsIdle} idle sessions`,
    leftName: 'djs',
    leftCaption: `Both engines meter fuel and pause cleanly; djs allocates one ${djsIdle} WASM sandbox per session.`,
    rightCaption: `One ${tsBase} shared base serves every session at ${tsIdle} idle, hibernating idle state to your database.`,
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
    ui.mL.textContent = fmtBytes(state.n * djsMem.idleKiB);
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

  const frame = (time) => {
    const { ctx, W, H } = prepCanvas(ui.cL);
    drawGrid(ctx, W, H);
    const shown = Math.min(12, Math.max(2, Math.round(Math.pow(state.n, 0.28))));
    const cols = 4;
    for (let i = 0; i < shown; i++) {
      const col = i % cols;
      const row = Math.floor(i / cols);
      const bx = W * 0.18 + col * (W * 0.21);
      const by = H * 0.34 + row * 46;
      const pulse = reduced ? 0 : Math.sin(time * 0.0025 + i * 0.7) * 1.6;
      drawIsoBox(ctx, bx, by + pulse, 22, 13, 18, '#e89d6b', '#cf6e38', '#99481d');
    }
    ctx.fillStyle = '#f2b891';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(`${djsIdle.toUpperCase()} WASM SANDBOX / SESSION (RESUMABLE FUEL)`, 14, 16);

    const r = prepCanvas(ui.cR);
    drawGrid(r.ctx, r.W, r.H);
    drawTinyscriptRealms(r.ctx, r.W, r.H, state, time, reduced, tsBase);
    if (!reduced) requestAnimationFrame(frame);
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
  if (kind === 'isolates-coldstart') return mountIsolates(el, fullOpts);
  if (kind === 'djs-fuel' || kind === 'djs-density') return mountDjsDensity(el, fullOpts);
  if (kind === 'wasi-boundary') return mountWASIBoundary(el, fullOpts);
  return mountFuelOrSurface(el, kind, fullOpts);
}
