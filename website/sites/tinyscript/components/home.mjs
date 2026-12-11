// Interactive choreography for the homepage (/):
// 1. Real rigged SVG presence ants (ant.svg + ant.mjs high-speed camera gait)
//    encased in amber tiles over the Signal Yellow hero grid, waking & hibernating
// 2. Global competitor store (quickjs-wasi default, djs, V8 isolates, QuickJS-ng)
// 3. Four 2x HiDPI truthful interactive exhibits (Memory/Offload, Scheduler+Event Loop, Sandbox, Compiler)
// 4. Scroll reveals, sticky-rail progress fill, and cursor-tracked card spotlights

import { makeAnt, advance, BODY, CENTER } from './ant.mjs';

const REDUCED = matchMedia('(prefers-reduced-motion: reduce)').matches;

// ---------------------------------------------------------------------------
// Build-time XML-generated facts island (data/facts.xml, data/wasm-host.xml,
// examples/session-memory/results.xml). Missing keys throw loudly; no fallbacks.
// ---------------------------------------------------------------------------
function loadExhibitFacts() {
  const node = document.querySelector('script[type="application/json"][data-exhibit-facts]');
  if (!node || !node.textContent.trim()) {
    throw new Error('Missing build-time <script type="application/json" data-exhibit-facts> island');
  }
  const data = JSON.parse(node.textContent);
  if (!data || !data.facts || !data.sessionMemory || !data.wasmHost) {
    throw new Error('Malformed data-exhibit-facts JSON: expected facts, sessionMemory, and wasmHost');
  }
  return data;
}

const EXHIBIT_DATA = loadExhibitFacts();

function requireFact(key) {
  const val = EXHIBIT_DATA.facts[key];
  if (typeof val !== 'string' || !val.length) {
    throw new Error(`Missing build-time fact: ${key}`);
  }
  return val;
}

function requireSessionMemory(id) {
  const row = EXHIBIT_DATA.sessionMemory[id];
  if (!row || typeof row.idleKiB !== 'number' || typeof row.baseKiB !== 'number') {
    throw new Error(`Missing build-time sessionMemory entry: ${id}`);
  }
  return row;
}

function requireWASMHost(id) {
  const row = EXHIBIT_DATA.wasmHost[id];
  if (
    !row
    || typeof row.wasmMs !== 'number'
    || typeof row.wasiMs !== 'number'
    || typeof row.nativeMs !== 'number'
    || typeof row.qjsMs !== 'number'
  ) {
    throw new Error(`Missing build-time wasmHost entry: ${id}`);
  }
  return row;
}

function competitorMemory(id) {
  const m = requireSessionMemory(id);
  return {
    kibPerSession: m.idleKiB,
    canOffload: Boolean(m.canOffload),
    offloadRawKiB: m.offloadRawKiB,
    offloadGzKiB: m.offloadGzKiB,
    offloadNote: m.offloadNote,
  };
}

// ---------------------------------------------------------------------------
// Competitor profiles (all measurements populated from XML-generated JSON)
// ---------------------------------------------------------------------------
const COMPETITORS = {
  'quickjs-wasi': {
    id: 'quickjs-wasi',
    name: 'quickjs-wasi',
    accent: '#e09f52',
    ...competitorMemory('quickjs-wasi'),
    schedMode: 'sync-block',
    heavyGapMs: 255,
    loopStallMs: 37,
    redosStallMs: 80,
    surfaceLabel: '12 WASI imports + preopen FS layer',
    surfacePorts: ['fd_read', 'fd_write', 'path_open', 'clock_time', 'random_get', 'environ'],
    surfaceWarning: 'Requires WASI host shims & capability mapping',
    laneTag: 'double-interpreted · no direct WASM',
    laneSteps: ['JS', 'QJS bytecode', 'QJS VM in WASM', 'WASM host'],
    laneSpeed: 0.24,
    laneFoot: 'Interpreter inside WASM · ignores TS types',
  },
  djs: {
    id: 'djs',
    name: 'djs',
    accent: '#d97a4b',
    ...competitorMemory('djs'),
    schedMode: 'resumable-fuel',
    heavyGapMs: 2,
    loopStallMs: 2,
    redosStallMs: 2,
    surfaceLabel: 'WASM sandbox · skips Intl & Temporal',
    surfacePorts: ['wasm_mem', 'host_fn', 'no_intl', 'no_temporal'],
    surfaceWarning: `${requireFact('test262.djs.all.pct')} test262 · WASM-only, no native C11`,
    laneTag: 'no standalone .wasm lane',
    laneSteps: ['JS', 'Bytecode', 'Rust interpreter'],
    laneSpeed: 0.36,
    laneFoot: 'Rust interpreter only · no direct .wasm',
  },
  isolates: {
    id: 'isolates',
    name: 'V8 isolates',
    accent: '#7aa2f7',
    ...competitorMemory('isolates'),
    schedMode: 'os-thread',
    heavyGapMs: 1,
    loopStallMs: 5,
    redosStallMs: 5,
    surfaceLabel: 'C++ embedder API · OS sandbox required',
    surfacePorts: ['jit_rwx', 'cpp_bind', 'heap_ptr', 'os_thread', 'gc_stop', 'shared_proc'],
    surfaceWarning: 'V8 docs: isolates are not a security boundary',
    laneTag: 'requires JIT · no no-JIT lane',
    laneSteps: ['JS', 'V8 JIT', 'Machine code'],
    laneSpeed: 0.94,
    laneFoot: 'JIT only · blocked on no-JIT hosts',
  },
  'quickjs-ng': {
    id: 'quickjs-ng',
    name: 'QuickJS-ng',
    accent: '#b48ead',
    ...competitorMemory('quickjs-ng'),
    schedMode: 'sync-block',
    heavyGapMs: 250,
    loopStallMs: 25,
    redosStallMs: 60,
    surfaceLabel: 'Native C11 · optional libc / POSIX stdlib',
    surfacePorts: ['libc_malloc', 'std_open', 'os_exec', 'c_reentry', 'no_temporal', 'no_intl'],
    surfaceWarning: 'Caller strips std/os · C stack cannot pause',
    laneTag: 'no standalone .wasm lane',
    laneSteps: ['JS', 'Bytecode', 'C interpreter'],
    laneSpeed: 0.42,
    laneFoot: 'C interpreter only · no direct .wasm',
  },
};

const STORE = {
  competitor: 'quickjs-wasi',
  listeners: new Set(),
  setCompetitor(id) {
    if (!COMPETITORS[id] || this.competitor === id) return;
    this.competitor = id;
    for (const fn of this.listeners) fn(COMPETITORS[id]);
    document.querySelectorAll('[data-competitor-choice]').forEach((btn) => {
      const on = btn.dataset.competitorChoice === id;
      btn.setAttribute('aria-pressed', on ? 'true' : 'false');
      btn.classList.toggle('is-active', on);
    });
  },
  current() {
    return COMPETITORS[this.competitor];
  },
  subscribe(fn) {
    this.listeners.add(fn);
    return () => this.listeners.delete(fn);
  },
};

document.addEventListener('click', (event) => {
  const btn = event.target.closest('[data-competitor-choice]');
  if (!btn) return;
  STORE.setCompetitor(btn.dataset.competitorChoice);
});

// ---------------------------------------------------------------------------
// 1. Hero Canvas: Amber-Encased Rigged Presence Ants (ant.svg + ant.mjs)
//    Uses the tinyactors.dev rigged SVG ant and real high-speed camera gait
//    model (Wahl, Pfeffer & Wittlinger 2015). Dormant ants hibernate tucked
//    inside translucent amber squares like offloaded VM sessions, waking in
//    lively bursts (or under cursor proximity) with real planted-foot motion
//    before folding back into amber stillness.
// ---------------------------------------------------------------------------
function buildAntRig(svgText) {
  const svg = new DOMParser().parseFromString(svgText, 'image/svg+xml');
  const pivots = {};
  for (const el of svg.querySelectorAll('[data-pivot]')) {
    pivots[el.id] = el.getAttribute('data-pivot').split(' ').map(Number);
  }
  const JOINTS = new Set([
    'head', 'gaster', 'petiole',
    'antenna-left', 'antenna-right',
    'mandible-left', 'mandible-right',
    'leg-front-left', 'leg-front-right',
    'leg-middle-left', 'leg-middle-right',
    'leg-hind-left', 'leg-hind-right',
  ]);
  const parts = [];
  for (const path of svg.querySelectorAll('#ant path')) {
    const chain = [];
    for (let el = path; el && el.id !== 'ant'; el = el.parentElement) {
      if (JOINTS.has(el.id)) chain.unshift(el.id);
    }
    parts.push({
      path: new Path2D(path.getAttribute('d')),
      fill: path.getAttribute('fill'),
      chain,
    });
  }
  return { parts, pivots };
}

function hashCell(col, row) {
  const s = Math.sin(col * 127.1 + row * 311.7) * 43758.5453123;
  return s - Math.floor(s);
}

function initHeroShader() {
  const canvas = document.querySelector('#preview-hero-shader');
  if (!canvas) return;
  const hero = canvas.closest('.zine-hero');
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  const CELL = 80; // aligned to 2x2 cells of the hero's 40px drafting grid
  const ANT_LENGTH = 46; // px body length (mandibles to gaster tip) inside 80px amber tile
  const ANT_SCALE = ANT_LENGTH / BODY;
  const INK = '#302B28';
  const PINE = '#255E45';

  let rig = null;
  let cells = [];
  let textGuard = null;
  let width = 0;
  let height = 0;
  let dpr = 1;
  let mx = -9999;
  let my = -9999;
  let visible = true;
  let raf = 0;
  let last = 0;

  const measureTextGuard = () => {
    const lead = hero?.querySelector('.zine-hero__lede');
    const title = hero?.querySelector('h1');
    if (!title) { textGuard = null; return; }
    const cr = canvas.getBoundingClientRect();
    const tr = title.getBoundingClientRect();
    const lr = lead ? lead.getBoundingClientRect() : tr;
    textGuard = {
      left: Math.min(tr.left, lr.left) - cr.left - 18,
      top: Math.min(tr.top, lr.top) - cr.top - 14,
      right: Math.max(tr.right, lr.right) - cr.left + 18,
      bottom: Math.max(tr.bottom, lr.bottom) - cr.top + 14,
    };
  };

  const buildCells = () => {
    const cols = Math.ceil(width / CELL) + 1;
    const rows = Math.ceil(height / CELL) + 1;
    const next = [];
    for (let row = 0; row < rows; row++) {
      for (let col = 0; col < cols; col++) {
        const seed = hashCell(col, row);
        const seed2 = hashCell(col + 17, row + 43);
        const seed3 = hashCell(col + 71, row + 13);
        // ~45% of amber squares hold an ant so the hero stays editorial and breathable
        if (seed < 0.55) continue;
        const cx = col * CELL + CELL * 0.5;
        const cy = row * CELL + CELL * 0.5;
        const heading = seed2 * 360;
        const period = 7.5 + seed2 * 6.5;
        const phaseOffset = seed3 * period;
        const body = makeAnt({
          x: cx,
          y: cy,
          heading,
          scale: ANT_SCALE,
          seed: col * 31 + row * 17 + 1,
          tuck: 1,
          alpha: 0.44,
          target: { v: 0, w: 0, tuck: 1, greet: 0, idle: 0, eat: 0, alpha: 0.44 },
        });
        advance(body, 0);
        // Pre-wake a couple of right-side specimens so initial render shows both
        // hibernating amber ants and live moving ants right away
        const startAwake = cx > width * 0.52 && seed > 0.87;
        if (startAwake) {
          body.tuck = 0;
          body.alpha = 1;
          body.target.tuck = 0;
          body.target.alpha = 1;
          body.target.w = seed2 > 0.5 ? 165 : -165;
          body.target.greet = 0.85;
          body.target.idle = 1;
          for (let step = 0; step < 18; step++) advance(body, 1 / 30);
        }
        next.push({
          col,
          row,
          cx,
          cy,
          seed,
          seed2,
          period,
          phaseOffset: startAwake ? 0.5 : phaseOffset,
          burstDur: 2.3 + seed3 * 1.1,
          flipDir: seed2 > 0.5 ? 1 : -1,
          nextFlip: 0.35 + seed3 * 0.4,
          awakeFrac: startAwake ? 1 : 0,
          body,
        });
      }
    }
    cells = next;
  };

  const resize = () => {
    const box = canvas.getBoundingClientRect();
    const nextDpr = Math.min(2, devicePixelRatio || 1);
    const w = Math.max(1, Math.round(box.width * nextDpr));
    const h = Math.max(1, Math.round(box.height * nextDpr));
    if (w === canvas.width && h === canvas.height && nextDpr === dpr) return;
    dpr = nextDpr;
    width = Math.max(1, box.width);
    height = Math.max(1, box.height);
    canvas.width = w;
    canvas.height = h;
    measureTextGuard();
    buildCells();
    if (rig) drawFrame(performance.now(), 0);
  };

  const applyJoint = (joint) => {
    if (!joint) return;
    const [x, y] = joint.at;
    ctx.translate(x, y);
    ctx.rotate((joint.angle * Math.PI) / 180);
    if (joint.scale !== 1) ctx.scale(joint.scale, joint.scale);
    ctx.translate(-x, -y);
  };

  const resolveJoints = (pose) => {
    const fold = -38 * pose.tuck;
    const m = 9 * pose.mandible;
    const j = {
      head: { at: rig.pivots.head, angle: pose.headYaw, scale: 1 - 0.03 * pose.tuck - (pose.headDip ?? 0) },
      gaster: { at: rig.pivots.gaster, angle: pose.gasterYaw, scale: 1 },
      petiole: { at: rig.pivots.petiole, angle: pose.petioleYaw, scale: 1 },
      'antenna-left': { at: rig.pivots['antenna-left'], angle: pose.antL + fold, scale: 1 },
      'antenna-right': { at: rig.pivots['antenna-right'], angle: -(pose.antR + fold), scale: 1 },
      'mandible-left': { at: rig.pivots['mandible-left'], angle: -m, scale: 1 },
      'mandible-right': { at: rig.pivots['mandible-right'], angle: m, scale: 1 },
    };
    for (const [id, leg] of Object.entries(pose.legs)) {
      j[id] = { at: rig.pivots[id], angle: leg.angle, scale: leg.scale };
    }
    return j;
  };

  const stepCell = (cell, t, dt) => {
    const a = cell.body;
    const phase = (t + cell.phaseOffset) % cell.period;
    const timerAwake = phase < cell.burstDur;
    const pointerDist = Math.hypot(cell.cx - mx, cell.cy - my);
    const pointerAwake = pointerDist < 125;
    const awake = timerAwake || pointerAwake;

    cell.awakeFrac += ((awake ? 1 : 0) - cell.awakeFrac) * Math.min(1, dt * 4.5);

    if (awake) {
      a.target.tuck = 0;
      a.target.alpha = 1;
      a.target.greet = 0.9;
      a.target.idle = 1.0;

      // Spasmic alternating turn-in-place & micro-scuttle inside the 80px amber square,
      // solved entirely through ant.mjs's real planted-foot alternating tripod gait.
      cell.nextFlip -= dt;
      if (cell.nextFlip <= 0) {
        cell.flipDir *= -1;
        cell.nextFlip = 0.32 + ((Math.sin(t * 7.3 + cell.seed * 41) + 1) * 0.5) * 0.48;
      }

      const offX = a.x - cell.cx;
      const offY = a.y - cell.cy;
      const offDist = Math.hypot(offX, offY);
      if (offDist > 11) {
        // Steer naturally back toward the square center when reaching the amber wall
        const toCenter = (Math.atan2(-offX, offY) * 180) / Math.PI;
        const err = ((toCenter - a.heading + 540) % 360) - 180;
        a.target.w = Math.max(-210, Math.min(210, err * 4.2));
        a.target.v = Math.abs(err) < 50 ? 28 : 4;
      } else {
        const twitch = Math.sin(t * 9.5 + cell.seed * 53);
        a.target.w = cell.flipDir * (145 + Math.abs(twitch) * 85);
        a.target.v = twitch > 0.25 ? 24 : 0;
      }
    } else {
      // Hibernate back into amber stillness: fold legs & antennae along body
      a.target.v = 0;
      a.target.w = 0;
      a.target.greet = 0;
      a.target.idle = 0;
      a.target.tuck = 1;
      a.target.alpha = 0.44;
      // Gently recenter when fully tucked so cells never drift across cycles
      if (a.tuck > 0.85) {
        a.x += (cell.cx - a.x) * Math.min(1, dt * 2.5);
        a.y += (cell.cy - a.y) * Math.min(1, dt * 2.5);
      }
    }

    if (dt > 0) advance(a, dt);
  };

  const drawFrame = (now, dt) => {
    const t = now * 0.001;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, width, height);

    // Subtle orthogonal host bus pulses gliding along the 80px grid rows
    const rows = Math.ceil(height / CELL);
    for (let r = 0; r < rows; r++) {
      const rh = hashCell(r, 11);
      if (rh < 0.64) continue;
      const pulseX = (((t * (72 + rh * 90) + rh * 600) % (width + 240)) - 120);
      const grad = ctx.createLinearGradient(pulseX - 70, 0, pulseX + 70, 0);
      grad.addColorStop(0, 'rgba(25, 77, 61, 0)');
      grad.addColorStop(0.5, 'rgba(25, 77, 61, 0.085)');
      grad.addColorStop(1, 'rgba(25, 77, 61, 0)');
      ctx.fillStyle = grad;
      ctx.fillRect(pulseX - 70, r * CELL + 4, 140, CELL - 8);
    }

    for (const cell of cells) {
      if (!REDUCED) stepCell(cell, t, dt);

      const a = cell.body;
      const aw = cell.awakeFrac;
      // Softly hush cells overlapping the actual H1 + subtitle rect on every viewport
      // so typography always has effortless AAA contrast while surrounding amber tiles shine.
      let headlineGuard = 1;
      if (textGuard) {
        const dx = Math.max(textGuard.left - cell.cx, 0, cell.cx - textGuard.right);
        const dy = Math.max(textGuard.top - cell.cy, 0, cell.cy - textGuard.bottom);
        const dText = Math.hypot(dx, dy);
        headlineGuard = 0.14 + 0.86 * Math.min(1, dText / 52);
      }
      const v = cell.cy / Math.max(height, 1);
      const edgeFade = Math.min(1, v / 0.08) * Math.min(1, (1 - v) / 0.10);
      const cellMask = headlineGuard * edgeFade;
      if (cellMask <= 0.02) continue;

      const x0 = cell.col * CELL + 4;
      const y0 = cell.row * CELL + 4;
      const sz = CELL - 8;

      // 1. Translucent amber resin tile backing
      ctx.save();
      ctx.globalAlpha = cellMask;
      ctx.beginPath();
      ctx.roundRect(x0, y0, sz, sz, 5);
      ctx.fillStyle = aw > 0.15
        ? `rgba(25, 77, 61, ${0.055 + aw * 0.065})`
        : 'rgba(182, 124, 12, 0.075)';
      ctx.fill();
      ctx.lineWidth = 1;
      ctx.strokeStyle = aw > 0.15
        ? `rgba(25, 77, 61, ${0.14 + aw * 0.28})`
        : 'rgba(150, 96, 8, 0.16)';
      ctx.stroke();

      // Clip interior so an active ant always stays framed inside its amber cell
      ctx.clip();

      // 2. Real rigged SVG presence ant posed by ant.mjs
      ctx.save();
      ctx.globalAlpha = cellMask * (0.28 + a.alpha * 0.52);
      ctx.translate(a.x, a.y);
      ctx.rotate(((a.heading + a.sway) * Math.PI) / 180);
      ctx.scale(a.scale, a.scale);
      ctx.translate(-CENTER[0], -CENTER[1]);
      const posed = resolveJoints(a.pose);
      for (const part of rig.parts) {
        ctx.save();
        for (const joint of part.chain) applyJoint(posed[joint]);
        ctx.fillStyle = part.fill === INK ? INK : part.fill === PINE ? PINE : part.fill;
        ctx.fill(part.path);
        ctx.restore();
      }
      ctx.restore();

      // 3. Subtle diagonal amber glass sheen over the cell (stronger when encased/dormant)
      const gloss = ctx.createLinearGradient(x0, y0, x0 + sz, y0 + sz);
      gloss.addColorStop(0, `rgba(255, 250, 210, ${(0.22 - aw * 0.12) * cellMask})`);
      gloss.addColorStop(0.45, 'rgba(255, 240, 175, 0)');
      gloss.addColorStop(1, `rgba(176, 118, 10, ${(0.09 - aw * 0.05) * cellMask})`);
      ctx.fillStyle = gloss;
      ctx.fillRect(x0, y0, sz, sz);
      ctx.restore();
    }
  };

  const frame = (now) => {
    raf = 0;
    if (!visible || document.hidden || !rig) return;
    const dt = last ? Math.min(0.05, (now - last) / 1000) : 1 / 60;
    last = now;
    drawFrame(now, dt);
    if (!REDUCED) raf = requestAnimationFrame(frame);
  };

  const kick = () => {
    if (!raf && visible && !document.hidden && rig) {
      last = 0;
      raf = requestAnimationFrame(frame);
    }
  };

  hero?.addEventListener('pointermove', (e) => {
    const r = canvas.getBoundingClientRect();
    mx = e.clientX - r.left;
    my = e.clientY - r.top;
  }, { passive: true });

  hero?.addEventListener('pointerleave', () => {
    mx = -9999;
    my = -9999;
  }, { passive: true });

  addEventListener('resize', resize, { passive: true });
  document.addEventListener('visibilitychange', () => {
    if (!document.hidden) kick();
  });

  if ('IntersectionObserver' in window && hero) {
    const io = new IntersectionObserver((entries) => {
      visible = entries.some((e) => e.isIntersecting);
      if (visible) kick();
    }, { threshold: 0.01 });
    io.observe(hero);
  }

  fetch('/assets/brand/ant.svg')
    .then((r) => (r.ok ? r.text() : ''))
    .then((svgText) => {
      if (!svgText) return;
      rig = buildAntRig(svgText);
      resize();
      if (REDUCED) drawFrame(performance.now(), 0);
      else kick();
    })
    .catch(() => {});
}

// ---------------------------------------------------------------------------
// Shared 2D Canvas Primitives (2x HiDPI)
// ---------------------------------------------------------------------------
function prepCanvas(cv, fallbackW = 540, fallbackH = 266) {
  const dpr = Math.min(devicePixelRatio || 1, 2);
  const W = Math.max(260, Math.round(cv.clientWidth || fallbackW));
  const H = Math.max(190, Math.round(cv.clientHeight || fallbackH));
  if (cv.width !== W * dpr || cv.height !== H * dpr) {
    cv.width = W * dpr;
    cv.height = H * dpr;
  }
  const ctx = cv.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, W, H);
  return { ctx, W, H };
}

function fmtBytes(kib) {
  if (kib <= 0.01) return '0 B';
  if (kib < 1024) return `${kib < 10 ? kib.toFixed(1) : Math.round(kib)} KB`;
  if (kib < 1024 * 1024) {
    const mb = kib / 1024;
    return `${mb < 10 ? mb.toFixed(1) : Math.round(mb)} MB`;
  }
  const gb = kib / (1024 * 1024);
  return `${gb < 10 ? gb.toFixed(1) : Math.round(gb)} GB`;
}

function quadBezier(p0, p1, p2, t) {
  const u = 1 - t;
  return [
    u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0],
    u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1],
  ];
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

function drawGlowDot(ctx, x, y, r, color = '#f0db4f', alpha = 1) {
  ctx.save();
  ctx.globalAlpha = alpha;
  const g = ctx.createRadialGradient(x, y, 0.5, x, y, r * 3.2);
  g.addColorStop(0, color);
  g.addColorStop(0.45, `${color}88`);
  g.addColorStop(1, `${color}00`);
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

function drawStorageStack(ctx, sx, sy, layers, label, subLabel, colorTop, colorLeft, colorRight, active, pulse) {
  ctx.save();
  if (active) {
    ctx.strokeStyle = `${colorTop}66`;
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    ctx.ellipse(sx, sy + 12, 22 + pulse * 4, 8 + pulse * 2, 0, 0, Math.PI * 2);
    ctx.stroke();
  }
  const n = Math.max(1, Math.min(8, layers));
  const stepH = n > 4 ? 7.5 : 9.5;
  for (let i = 0; i < n; i++) {
    const ly = sy + 4 - i * stepH;
    drawIsoBox(
      ctx, sx, ly, 18, 10, 6,
      active ? colorTop : '#2a241e',
      active ? colorLeft : '#1e1915',
      active ? colorRight : '#14100d',
      1,
    );
  }
  ctx.fillStyle = active ? colorTop : '#9a8c7a';
  ctx.font = '700 8.5px ui-monospace, monospace';
  ctx.textAlign = 'center';
  ctx.fillText(label, sx, sy - (n - 1) * stepH - 12);
  ctx.fillStyle = active ? '#faf6ee' : '#8a7d6c';
  ctx.font = '600 8.5px ui-monospace, monospace';
  ctx.fillText(subLabel, sx, sy + 26);
  ctx.restore();
}

function runVisibleLoop(el, drawFn) {
  let visible = false;
  let raf = 0;
  let last = performance.now();

  const tick = (now) => {
    raf = 0;
    const dt = Math.min(0.05, Math.max(0.001, (now - last) / 1000));
    last = now;
    drawFn(now / 1000, dt);
    if (!REDUCED && visible) raf = requestAnimationFrame(tick);
  };

  const kick = () => {
    if (!raf) {
      last = performance.now();
      raf = requestAnimationFrame(tick);
    }
  };

  if ('IntersectionObserver' in window) {
    const io = new IntersectionObserver((entries) => {
      visible = entries.some((e) => e.isIntersecting);
      if (visible) kick();
    }, { rootMargin: '120px 0px', threshold: 0.01 });
    io.observe(el);
  } else {
    visible = true;
    kick();
  }

  drawFn(1.2, 0.016);
  return { kick };
}

// ---------------------------------------------------------------------------
// Exhibit 01: 1,000,000-Instance Round-Robin Obelisk & Rings
// Backed directly by measured isolated runs in examples/round-robin/results.xml.
// Central 3D obelisk = log-scale total RAM; concentric perspective rings =
// isolated JS runtimes whose elevation tracks RAM and rotation tracks measured
// round-robin hot-swap speed through the front active execution gate.
// ---------------------------------------------------------------------------
function mountObeliskExhibit(el) {
  const dataNode = el.querySelector('[data-round-robin]');
  if (!dataNode || !dataNode.textContent.trim()) {
    throw new Error('Missing build-time <script type="application/json" data-round-robin> island');
  }
  const dataset = JSON.parse(dataNode.textContent);
  if (!dataset || !Array.isArray(dataset.engines) || !dataset.engines.length || typeof dataset.hostRamGB !== 'number') {
    throw new Error('Malformed data-round-robin JSON: expected engines[] and hostRamGB');
  }

  const palette = {
    tinyscript: {
      stroke: '#f0db4f',
      ringGlow: 'rgba(240, 219, 79, 0.36)',
      top: '#fff299',
      left: '#e6c935',
      right: '#9c8618',
      gate: '#4ad695',
      text: '#f0db4f',
      radiusScale: 0.78,
      boxes: 14,
      dashed: false,
    },
    djs: {
      stroke: '#68a8e8',
      ringGlow: 'rgba(104, 168, 232, 0.26)',
      top: '#a9d4ff',
      left: '#4381bf',
      right: '#214870',
      gate: '#68a8e8',
      text: '#8dc2f7',
      radiusScale: 0.94,
      boxes: 12,
      dashed: false,
    },
    'quickjs-wasi': {
      stroke: '#eb6b64',
      ringGlow: 'rgba(235, 107, 100, 0.28)',
      top: '#ffa39e',
      left: '#c24740',
      right: '#75231f',
      gate: '#eb6b64',
      text: '#f58c86',
      radiusScale: 1.08,
      boxes: 12,
      dashed: false,
    },
    isolates: {
      stroke: '#b68cf0',
      ringGlow: 'rgba(182, 140, 240, 0.28)',
      top: '#dec4ff',
      left: '#9368d4',
      right: '#543387',
      gate: '#b68cf0',
      text: '#cfb2fa',
      radiusScale: 1.22,
      boxes: 10,
      dashed: true,
    },
  };

  const engines = dataset.engines.map((eng) => ({
    ...eng,
    measured: eng.measured !== false && typeof eng.usPerEvent === 'number' && typeof eng.eventsPerSec === 'number',
    style: palette[eng.id] || palette.djs,
  }));

  const hostRamGB = dataset.hostRamGB;
  const hostRamBytes = hostRamGB * 1e9;
  const measuredEps = engines.map((e) => e.eventsPerSec).filter((v) => typeof v === 'number' && v > 0);
  const maxEps = Math.max(1, ...measuredEps);

  const stops = [
    { label: '1', slider: 0, n: 1 },
    { label: '100', slider: 200, n: 100 },
    { label: '10k', slider: 400, n: 10000 },
    { label: '1M', slider: 600, n: 1000000 },
  ];

  const state = {
    slider: 600, // 10^(600/100) = 1,000,000 live isolated instances default
    playing: !REDUCED,
    rings: engines.map((e, i) => ({
      id: e.id,
      angle: i * 0.55,
      curY: null,
      gateFlash: 0,
      lastGateBox: -1,
    })),
  };

  const sliderToCount = (raw) => {
    const v = Number(raw);
    for (const s of stops) {
      if (Math.abs(v - s.slider) <= 2) return s.n;
    }
    if (Math.abs(v - 100) <= 2) return 10;
    if (Math.abs(v - 300) <= 2) return 1000;
    if (Math.abs(v - 500) <= 2) return 100000;
    const n = Math.round(Math.pow(10, v / 100));
    if (n >= 100000) return Math.round(n / 10000) * 10000;
    if (n >= 10000) return Math.round(n / 1000) * 1000;
    if (n >= 1000) return Math.round(n / 100) * 100;
    if (n >= 100) return Math.round(n / 10) * 10;
    return Math.max(1, n);
  };

  const fmtCount = (n) => n.toLocaleString('en-US');
  const fmtBytesDecimal = (b) => {
    if (b >= 1e12) return `${(b / 1e12).toFixed(2)} TB`;
    if (b >= 1e11) return `${Math.round(b / 1e9)} GB`;
    if (b >= 1e9) return `${(b / 1e9).toFixed(1)} GB`;
    if (b >= 1e7) return `${Math.round(b / 1e6)} MB`;
    if (b >= 1e6) return `${(b / 1e6).toFixed(1)} MB`;
    return `${Math.round(b / 1e3)} KB`;
  };
  const fmtUs = (u) => (u < 10 ? `${u.toFixed(2)} µs/ev` : `${u.toFixed(1)} µs/ev`);
  const fmtEps = (eps) => (eps >= 1e6 ? `${(eps / 1e6).toFixed(2)}M/s` : `${Math.round(eps / 1e3)}k/s`);

  el.innerHTML = `
    <div class="zine-stage__bar zine-stage__bar--obelisk">
      <div class="zine-stage__obelisk-top">
        <span class="zine-stage__label">Empty isolated realms</span>
        <div class="zine-stage__obelisk-controls">
          <div class="zine-stage__btn-group" role="group" aria-label="Preset empty isolated realm counts">
            ${stops.map((s) => `<button type="button" class="zine-stage__btn zine-stage__btn--xs${s.slider === state.slider ? ' is-active' : ''}" data-ob-stop="${s.slider}">${s.label}</button>`).join('')}
          </div>
          <button type="button" class="zine-stage__btn zine-stage__btn--xs" data-ob-toggle aria-pressed="${state.playing ? 'true' : 'false'}">${state.playing ? 'Pause' : 'Play'}</button>
        </div>
      </div>
      <label class="zine-stage__obelisk-slider">
        <input class="zine-stage__slider" data-ob-slider type="range" min="0" max="600" step="1" value="${state.slider}" aria-label="Number of empty isolated realms, from 1 to 1,000,000">
        <strong class="zine-stage__count zine-stage__count--wide" data-ob-count>1,000,000</strong>
      </label>
    </div>
    <div class="zine-stage__canvas-wrap zine-stage__canvas-wrap--obelisk" data-ob-stage>
      <canvas class="zine-stage__canvas" aria-label="3D perspective obelisk comparing empty isolated realm RAM and round-robin switching speed up to 1,000,000 realms"></canvas>
      <div class="zine-stage__ob-tip" data-ob-tip hidden role="status" aria-live="polite"></div>
    </div>
    <div class="zine-stage__ob-legend" role="list" aria-label="Isolated runtimes">
      ${engines.map((e) => `
        <button type="button" class="zine-stage__ob-chip" data-ob-chip="${e.id}" aria-label="Inspect ${e.name} empty isolated realm numbers">
          <span class="zine-stage__swatch${e.measured ? '' : ' zine-stage__swatch--dashed'}" style="${e.measured ? `background:${e.style.stroke}` : `border-color:${e.style.stroke}`}"></span>
          <span class="zine-stage__ob-chip-name">${e.name}</span>
        </button>
      `).join('')}
    </div>
  `;

  const slider = el.querySelector('[data-ob-slider]');
  const countEl = el.querySelector('[data-ob-count]');
  const stopBtns = [...el.querySelectorAll('[data-ob-stop]')];
  const toggleBtn = el.querySelector('[data-ob-toggle]');
  const canvas = el.querySelector('canvas');
  const tipEl = el.querySelector('[data-ob-tip]');
  const chipBtns = [...el.querySelectorAll('[data-ob-chip]')];

  state.hoveredID = null;
  state.pinnedID = null;
  state.lastFrames = [];
  state.lastCx = 0;

  const ramBytesFor = (eng, n) => eng.baseBytes + n * eng.bytesPerInstance;
  const activeInspectID = () => state.hoveredID || state.pinnedID;

  const updateTooltip = () => {
    const id = activeInspectID();
    chipBtns.forEach((b) => {
      const on = b.dataset.obChip === id;
      b.classList.toggle('is-active', on);
      b.setAttribute('aria-pressed', state.pinnedID === b.dataset.obChip ? 'true' : 'false');
    });
    if (!id) {
      tipEl.hidden = true;
      return;
    }
    const eng = engines.find((e) => e.id === id);
    if (!eng) {
      tipEl.hidden = true;
      return;
    }
    const n = sliderToCount(state.slider);
    const ram = ramBytesFor(eng, n);
    const overHost = ram > hostRamBytes;
    const perRealm = eng.bytesPerInstance < 1024
      ? `${Math.round(eng.bytesPerInstance)} B`
      : eng.bytesPerInstance < 1024 * 1024
        ? `${(eng.bytesPerInstance / 1024).toFixed(eng.bytesPerInstance >= 100 * 1024 ? 0 : 1)} KiB`
        : `${(eng.bytesPerInstance / (1024 * 1024)).toFixed(eng.bytesPerInstance % (1024 * 1024) === 0 ? 0 : 2)} MiB`;

    tipEl.style.setProperty('--ob-accent', eng.style.stroke);
    const frame = state.lastFrames.find((f) => f.id === id);
    const placeBottom = frame && frame.y < (canvas.clientHeight || 412) * 0.48;
    tipEl.classList.toggle('is-bottom', Boolean(placeBottom));

    if (!eng.measured) {
      tipEl.innerHTML = `
        <div class="zine-stage__ob-tip-head">
          <span class="zine-stage__swatch zine-stage__swatch--dashed" style="border-color:${eng.style.stroke}"></span>
          <strong style="color:${eng.style.text}">${eng.name}</strong>
          <span class="zine-stage__ob-tip-ram${overHost ? ' is-danger' : ''}">${fmtBytesDecimal(ram)}</span>
        </div>
        <div class="zine-stage__ob-tip-row">
          <span>~${perRealm}/realm</span>
          <span>·</span>
          <span>switching speed not measured in harness</span>
        </div>
        <div class="zine-stage__ob-tip-iso">Cloudflare published empty-isolate baseline</div>
        <div class="zine-stage__ob-tip-basis">Reference RAM elevation only${overHost ? ` · exceeds ${hostRamGB} GB host` : ''}</div>
      `;
      tipEl.hidden = false;
      return;
    }

    const ramSessions = eng.ramMeasuredSessions || 100;
    const basis = eng.id === 'tinyscript'
      ? `Empty realm RAM from ${fmtCount(ramSessions)} measured realms · switch speed measured live at 1M sessions`
      : `Empty realm RAM & switch speed projected from ${fmtCount(ramSessions)} isolated realms${overHost ? ` · exceeds ${hostRamGB} GB host` : ''}`;
    const isoText = (eng.isolation || '').replace(/\bper instance\b/g, 'per isolated realm');
    tipEl.innerHTML = `
      <div class="zine-stage__ob-tip-head">
        <span class="zine-stage__swatch" style="background:${eng.style.stroke}"></span>
        <strong style="color:${eng.style.text}">${eng.name}</strong>
        <span class="zine-stage__ob-tip-ram${overHost ? ' is-danger' : ''}">${fmtBytesDecimal(ram)}</span>
      </div>
      <div class="zine-stage__ob-tip-row">
        <span>${fmtUs(eng.usPerEvent)}</span>
        <span>·</span>
        <span>${fmtEps(eng.eventsPerSec)}</span>
        <span>·</span>
        <span>${perRealm}/realm</span>
      </div>
      <div class="zine-stage__ob-tip-iso">${isoText}</div>
      <div class="zine-stage__ob-tip-basis">${basis}</div>
    `;
    tipEl.hidden = false;
  };

  const syncReadouts = () => {
    const n = sliderToCount(state.slider);
    countEl.textContent = fmtCount(n);
    stopBtns.forEach((b) => {
      const active = sliderToCount(Number(b.dataset.obStop)) === n;
      b.classList.toggle('is-active', active);
    });
    updateTooltip();
  };

  const drawCube3D = (ctx, x, y, size, topC, leftC, rightC, alpha, lit) => {
    const w = size * 0.62;
    const d = size * 0.34;
    const h = size * 0.72;
    ctx.save();
    ctx.globalAlpha = alpha;
    ctx.beginPath();
    ctx.moveTo(x, y - h - d);
    ctx.lineTo(x + w, y - h);
    ctx.lineTo(x, y - h + d);
    ctx.lineTo(x - w, y - h);
    ctx.closePath();
    ctx.fillStyle = lit ? '#ffffff' : topC;
    ctx.fill();
    ctx.beginPath();
    ctx.moveTo(x - w, y - h);
    ctx.lineTo(x, y - h + d);
    ctx.lineTo(x, y + d);
    ctx.lineTo(x - w, y);
    ctx.closePath();
    ctx.fillStyle = lit ? topC : leftC;
    ctx.fill();
    ctx.beginPath();
    ctx.moveTo(x + w, y - h);
    ctx.lineTo(x, y - h + d);
    ctx.lineTo(x, y + d);
    ctx.lineTo(x + w, y);
    ctx.closePath();
    ctx.fillStyle = lit ? leftC : rightC;
    ctx.fill();
    if (lit) {
      ctx.strokeStyle = 'rgba(255, 252, 224, 0.9)';
      ctx.lineWidth = 0.9;
      ctx.beginPath();
      ctx.moveTo(x, y - h - d);
      ctx.lineTo(x + w, y - h);
      ctx.lineTo(x + w, y);
      ctx.lineTo(x, y + d);
      ctx.lineTo(x - w, y);
      ctx.lineTo(x - w, y - h);
      ctx.closePath();
      ctx.stroke();
    }
    ctx.restore();
  };

  const drawRingArc = (ctx, cx, y, rx, ry, startA, endA, color, width, alpha, dashed = false) => {
    ctx.save();
    ctx.globalAlpha = alpha;
    ctx.strokeStyle = color;
    ctx.lineWidth = width;
    if (dashed) ctx.setLineDash([5, 4]);
    ctx.beginPath();
    ctx.ellipse(cx, y, rx, ry, 0, startA, endA);
    ctx.stroke();
    ctx.restore();
  };

  const drawObelisk = (ctx, cx, yBase, yPeak, halfBot, halfTop, ringElevations) => {
    const capH = 22;
    const shaftTop = yPeak + capH;

    ctx.save();
    const shadowG = ctx.createRadialGradient(cx, yBase + 4, 6, cx, yBase + 4, halfBot * 3.8);
    shadowG.addColorStop(0, 'rgba(0, 0, 0, 0.65)');
    shadowG.addColorStop(1, 'rgba(0, 0, 0, 0)');
    ctx.fillStyle = shadowG;
    ctx.beginPath();
    ctx.ellipse(cx, yBase + 6, halfBot * 3.6, 15, 0, 0, Math.PI * 2);
    ctx.fill();

    drawIsoBox(ctx, cx, yBase + 8, halfBot + 16, 11, 10, '#362e26', '#251f19', '#17120e', 1);
    drawIsoBox(ctx, cx, yBase + 1, halfBot + 8, 8, 7, '#42382e', '#2d251e', '#1c1611', 1);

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

    ctx.strokeStyle = 'rgba(241, 230, 210, 0.08)';
    ctx.lineWidth = 0.8;
    for (let i = 1; i <= 7; i++) {
      const f = i / 8;
      const sy = yBase - (yBase - shaftTop) * f;
      const hw = halfBot + (halfTop - halfBot) * f;
      ctx.beginPath();
      ctx.moveTo(cx - hw, sy);
      ctx.lineTo(cx, sy + 5.5);
      ctx.lineTo(cx + hw, sy);
      ctx.stroke();
    }

    for (const item of ringElevations) {
      const f = Math.max(0, Math.min(1, (yBase - item.y) / (yBase - shaftTop)));
      const hw = halfBot + (halfTop - halfBot) * f;
      ctx.save();
      ctx.strokeStyle = item.color;
      ctx.lineWidth = item.isOurs ? 2.4 : 1.7;
      ctx.globalAlpha = item.isOurs ? 0.95 : 0.72;
      ctx.beginPath();
      ctx.moveTo(cx - hw, item.y);
      ctx.lineTo(cx, item.y + 5.5);
      ctx.lineTo(cx + hw, item.y);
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

    ctx.strokeStyle = 'rgba(240, 219, 79, 0.28)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(cx, yPeak);
    ctx.lineTo(cx - halfTop, shaftTop);
    ctx.lineTo(cx - halfBot, yBase);
    ctx.stroke();

    ctx.strokeStyle = 'rgba(241, 230, 210, 0.26)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(cx, yPeak);
    ctx.lineTo(cx, yBase + 7);
    ctx.stroke();

    ctx.restore();
  };

  const elevationTicks = [
    { bytes: 1e6, label: '1 MB' },
    { bytes: 1e8, label: '100 MB' },
    { bytes: 1e9, label: '1 GB' },
    { bytes: hostRamBytes, label: `${hostRamGB} GB HOST`, isHost: true },
    { bytes: 1e11, label: '100 GB' },
    { bytes: 1e12, label: '1 TB' },
  ];

  const logMin = Math.log10(3.5e5);
  const logMax = Math.log10(1.2e13);

  const loop = runVisibleLoop(el, (_t, dt) => {
    const isNarrow = canvas.clientWidth > 0 && canvas.clientWidth < 460;
    const targetH = isNarrow ? 340 : 412;
    const { ctx, W, H } = prepCanvas(canvas, 560, targetH);

    const n = sliderToCount(state.slider);
    const compact = W < 470;
    const cx = compact ? W * 0.56 : W * 0.55;
    const yBase = H - 30;
    const yPeak = 22;
    const shaftTop = yPeak + 22;
    const usableH = yBase - shaftTop - 10;
    const baseR = compact ? Math.min(W * 0.30, 108) : Math.min(W * 0.26, 146);

    const bytesToY = (bytes) => {
      const lv = Math.log10(Math.max(3.5e5, bytes));
      const frac = Math.max(0, Math.min(1, (lv - logMin) / (logMax - logMin)));
      return yBase - 8 - frac * usableH;
    };

    ctx.clearRect(0, 0, W, H);
    ctx.save();
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.045)';
    ctx.lineWidth = 1;
    const floorR = baseR * 1.44;
    for (let k = 1; k <= 3; k++) {
      ctx.beginPath();
      ctx.ellipse(cx, yBase + 6, floorR * (k / 3), floorR * 0.26 * (k / 3), 0, 0, Math.PI * 2);
      ctx.stroke();
    }
    ctx.restore();

    const rulerX = compact ? 10 : 14;
    const tickLineEnd = cx - baseR * 1.16;
    for (const tk of elevationTicks) {
      const ty = bytesToY(tk.bytes);
      ctx.save();
      if (tk.isHost) {
        ctx.setLineDash([4, 4]);
        ctx.strokeStyle = 'rgba(235, 107, 100, 0.52)';
        ctx.lineWidth = 1.1;
        ctx.beginPath();
        ctx.moveTo(rulerX, ty);
        ctx.lineTo(W - 14, ty);
        ctx.stroke();
        ctx.setLineDash([]);

        ctx.fillStyle = 'rgba(235, 107, 100, 0.16)';
        ctx.strokeStyle = 'rgba(235, 107, 100, 0.65)';
        ctx.lineWidth = 1;
        ctx.font = '700 8.5px ui-monospace, monospace';
        const tw = ctx.measureText(tk.label).width + 10;
        ctx.beginPath();
        ctx.roundRect(rulerX, ty - 14, tw, 13, 3);
        ctx.fill();
        ctx.stroke();
        ctx.fillStyle = '#ffb5b0';
        ctx.textAlign = 'left';
        ctx.fillText(tk.label, rulerX + 5, ty - 4.5);
      } else {
        ctx.strokeStyle = 'rgba(241, 230, 210, 0.1)';
        ctx.lineWidth = 0.8;
        ctx.beginPath();
        ctx.moveTo(rulerX + 44, ty);
        ctx.lineTo(Math.max(rulerX + 52, tickLineEnd), ty);
        ctx.stroke();
        ctx.fillStyle = '#8b7e6d';
        ctx.font = '600 8.5px ui-monospace, monospace';
        ctx.textAlign = 'left';
        ctx.fillText(tk.label, rulerX, ty + 3);
      }
      ctx.restore();
    }

    const inspectID = activeInspectID();

    const ringFrames = engines.map((eng, idx) => {
      const rs = state.rings[idx];
      const ram = ramBytesFor(eng, n);
      const targetY = bytesToY(ram);
      if (rs.curY === null || REDUCED) {
        rs.curY = targetY;
      } else {
        rs.curY += (targetY - rs.curY) * Math.min(1, dt * 10);
      }

      const omega = eng.measured
        ? 2.45 * Math.pow(eng.eventsPerSec / maxEps, 0.72)
        : 0.22;
      if (state.playing) {
        rs.angle = (rs.angle + omega * dt) % (Math.PI * 2);
      }

      const rx = baseR * eng.style.radiusScale;
      const ry = rx * 0.28;
      const boxCount = Math.min(eng.style.boxes, Math.max(1, n));
      const backBoxes = [];
      const frontBoxes = [];
      let activeHit = false;

      for (let k = 0; k < boxCount; k++) {
        const theta = (rs.angle + (k / boxCount) * Math.PI * 2) % (Math.PI * 2);
        const cosT = Math.cos(theta);
        const sinT = Math.sin(theta);
        const bx = cx + cosT * rx;
        const by = rs.curY + sinT * ry;
        const persp = 0.68 + 0.40 * ((sinT + 1) * 0.5);
        const inGate = eng.measured && sinT > 0.92 && Math.abs(cosT) < 0.22;
        if (inGate) {
          activeHit = true;
          if (rs.lastGateBox !== k) {
            rs.lastGateBox = k;
            rs.gateFlash = 1;
          }
        }
        const entry = {
          x: bx,
          y: by,
          depth: sinT,
          size: (eng.id === 'tinyscript' ? 10 : eng.measured ? 8.8 : 7.8) * persp,
          alpha: (eng.measured ? 1 : 0.76) * (0.42 + 0.58 * ((sinT + 1) * 0.5)),
          lit: inGate,
        };
        if (sinT < 0) backBoxes.push(entry);
        else frontBoxes.push(entry);
      }

      if (!activeHit && rs.gateFlash > 0) {
        rs.gateFlash = Math.max(0, rs.gateFlash - dt * 4.5);
      } else if (activeHit) {
        rs.gateFlash = Math.max(rs.gateFlash, 0.65);
      }

      backBoxes.sort((a, b) => a.depth - b.depth);
      frontBoxes.sort((a, b) => a.depth - b.depth);

      const isFocused = !inspectID || inspectID === eng.id;
      const dim = isFocused ? 1 : 0.26;

      return { eng, rs, ram, y: rs.curY, rx, ry, backBoxes, frontBoxes, isFocused, dim };
    });

    state.lastFrames = ringFrames.map((rf) => ({ id: rf.eng.id, y: rf.y, rx: rf.rx, ry: rf.ry }));
    state.lastCx = cx;

    // PASS 1: Back arcs & back boxes behind obelisk
    for (const rf of ringFrames) {
      drawRingArc(ctx, cx, rf.y, rf.rx, rf.ry, Math.PI, Math.PI * 2, rf.eng.style.stroke, rf.eng.id === 'tinyscript' ? 1.8 : 1.25, 0.34 * rf.dim, Boolean(rf.eng.style.dashed));
      for (const b of rf.backBoxes) {
        drawCube3D(ctx, b.x, b.y, b.size, rf.eng.style.top, rf.eng.style.left, rf.eng.style.right, b.alpha * 0.72 * rf.dim, false);
      }
    }

    // PASS 2: Central 3D obelisk
    drawObelisk(
      ctx, cx, yBase, yPeak,
      compact ? 18 : 22,
      compact ? 9 : 11,
      ringFrames.map((rf) => ({ y: rf.y, color: rf.eng.style.stroke, isOurs: rf.eng.id === 'tinyscript' || inspectID === rf.eng.id })),
    );

    // Front execution axis guide
    ctx.save();
    ctx.setLineDash([2, 4]);
    ctx.strokeStyle = 'rgba(240, 219, 79, 0.16)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(cx, shaftTop + 14);
    ctx.lineTo(cx, yBase + 16);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.restore();

    // PASS 3: Front arcs, front boxes, and front active hot-swap gates
    const frontOrder = [...ringFrames].sort((a, b) => a.y - b.y);
    for (const rf of frontOrder) {
      const isHighlighted = inspectID === rf.eng.id;
      const isDashed = Boolean(rf.eng.style.dashed);
      if (rf.eng.id === 'tinyscript' || isHighlighted) {
        drawRingArc(ctx, cx, rf.y, rf.rx, rf.ry, 0, Math.PI, rf.eng.style.ringGlow, isHighlighted ? 8.5 : 6.5, (isHighlighted ? 0.65 : 0.42) * rf.dim, false);
      }
      drawRingArc(ctx, cx, rf.y, rf.rx, rf.ry, 0, Math.PI, rf.eng.style.stroke, (rf.eng.id === 'tinyscript' || isHighlighted) ? 2.4 : 1.5, 0.88 * rf.dim, isDashed);

      for (const b of rf.frontBoxes) {
        drawCube3D(ctx, b.x, b.y, b.size, rf.eng.style.top, rf.eng.style.left, rf.eng.style.right, b.alpha * rf.dim, b.lit && rf.isFocused);
      }

      if (!rf.eng.measured) continue;

      const gx = cx;
      const gy = rf.y + rf.ry;
      const pulse = rf.rs.gateFlash;
      ctx.save();
      if (pulse > 0.05 && rf.isFocused) {
        const g = ctx.createRadialGradient(gx, gy - 3, 1, gx, gy - 3, 18 + pulse * 6);
        g.addColorStop(0, rf.eng.style.ringGlow);
        g.addColorStop(1, 'rgba(0,0,0,0)');
        ctx.fillStyle = g;
        ctx.beginPath();
        ctx.arc(gx, gy - 3, 18 + pulse * 6, 0, Math.PI * 2);
        ctx.fill();
      }
      const gw = rf.eng.id === 'tinyscript' ? 11 : 9.5;
      const gh = rf.eng.id === 'tinyscript' ? 11 : 9.5;
      ctx.strokeStyle = pulse > 0.25 && rf.isFocused ? '#fff8cc' : rf.eng.style.gate;
      ctx.lineWidth = rf.eng.id === 'tinyscript' ? 1.6 : 1.2;
      ctx.globalAlpha = (0.55 + pulse * 0.45) * rf.dim;
      ctx.beginPath();
      ctx.moveTo(gx - gw + 3, gy - gh - 1);
      ctx.lineTo(gx - gw, gy - gh - 1);
      ctx.lineTo(gx - gw, gy + 5);
      ctx.lineTo(gx - gw + 3, gy + 5);
      ctx.moveTo(gx + gw - 3, gy - gh - 1);
      ctx.lineTo(gx + gw, gy - gh - 1);
      ctx.lineTo(gx + gw, gy + 5);
      ctx.lineTo(gx + gw - 3, gy + 5);
      ctx.stroke();
      ctx.restore();
    }
  });

  const hitTestRing = (clientX, clientY) => {
    const rect = canvas.getBoundingClientRect();
    const px = clientX - rect.left;
    const py = clientY - rect.top;
    let bestID = null;
    let bestScore = Infinity;
    for (const f of state.lastFrames) {
      const dx = px - state.lastCx;
      const dy = py - f.y;
      if (Math.abs(dx) > f.rx + 28) continue;
      const band = Math.max(f.ry + 14, 24);
      if (Math.abs(dy) > band) continue;
      const ellipseDist = Math.abs(Math.hypot(dx / f.rx, dy / Math.max(f.ry, 12)) - 1);
      const score = Math.abs(dy) * 0.65 + ellipseDist * 18;
      if (score < bestScore) {
        bestScore = score;
        bestID = f.id;
      }
    }
    return bestID;
  };

  canvas.addEventListener('pointermove', (ev) => {
    const hit = hitTestRing(ev.clientX, ev.clientY);
    if (hit !== state.hoveredID) {
      state.hoveredID = hit;
      canvas.style.cursor = hit ? 'pointer' : '';
      updateTooltip();
      loop.kick();
    }
  });

  canvas.addEventListener('pointerleave', () => {
    if (state.hoveredID !== null) {
      state.hoveredID = null;
      canvas.style.cursor = '';
      updateTooltip();
      loop.kick();
    }
  });

  canvas.addEventListener('click', (ev) => {
    const hit = hitTestRing(ev.clientX, ev.clientY);
    state.pinnedID = hit && state.pinnedID !== hit ? hit : null;
    updateTooltip();
    loop.kick();
  });

  chipBtns.forEach((btn) => {
    const id = btn.dataset.obChip;
    btn.addEventListener('mouseenter', () => {
      state.hoveredID = id;
      updateTooltip();
      loop.kick();
    });
    btn.addEventListener('mouseleave', () => {
      if (state.hoveredID === id) {
        state.hoveredID = null;
        updateTooltip();
        loop.kick();
      }
    });
    btn.addEventListener('focus', () => {
      state.hoveredID = id;
      updateTooltip();
      loop.kick();
    });
    btn.addEventListener('blur', () => {
      if (state.hoveredID === id) {
        state.hoveredID = null;
        updateTooltip();
        loop.kick();
      }
    });
    btn.addEventListener('click', () => {
      state.pinnedID = state.pinnedID === id ? null : id;
      updateTooltip();
      loop.kick();
    });
  });

  slider.addEventListener('input', () => {
    state.slider = Number(slider.value);
    syncReadouts();
    loop.kick();
  });

  stopBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.slider = Number(btn.dataset.obStop);
      slider.value = String(state.slider);
      syncReadouts();
      loop.kick();
    });
  });

  toggleBtn.addEventListener('click', () => {
    state.playing = !state.playing;
    toggleBtn.setAttribute('aria-pressed', state.playing ? 'true' : 'false');
    toggleBtn.textContent = state.playing ? 'Pause' : 'Play';
    if (state.playing) loop.kick();
  });

  syncReadouts();
}

// ---------------------------------------------------------------------------
// Exhibit 02: Scheduler + Visible Host Event Loop (100% truthful per engine)
// ---------------------------------------------------------------------------
function mountConcurrencyExhibit(el) {
  const state = {
    scenario: 'heavy', // 'heavy' | 'loop' | 'redos'
    age: 0,
  };

  el.innerHTML = `
    <div class="zine-stage__bar">
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-conc-action="heavy" aria-pressed="true">Heavy work (250 ms)</button>
        <button type="button" class="zine-stage__btn zine-stage__btn--warn" data-conc-action="loop" aria-pressed="false">Inject while(true)</button>
        <button type="button" class="zine-stage__btn zine-stage__btn--warn" data-conc-action="redos" aria-pressed="false">Trigger ReDoS</button>
      </div>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Host event loop and tenant scheduling comparison"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name">tinyscript · host event loop</span>
        <strong class="zine-stage__m-val" data-conc-ts>&lt; 2 ms gap · slices &amp; resumes</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-conc-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-conc-comp>255 ms freeze · 0 host ticks</strong>
      </div>
    </div>
  `;

  const btns = [...el.querySelectorAll('[data-conc-action]')];
  const tsValEl = el.querySelector('[data-conc-ts]');
  const compNameEl = el.querySelector('[data-conc-comp-name]');
  const compValEl = el.querySelector('[data-conc-comp]');
  const canvas = el.querySelector('canvas');

  const syncMetrics = () => {
    const comp = STORE.current();
    compNameEl.textContent = comp.name;

    if (state.scenario === 'heavy') {
      tsValEl.textContent = '< 2 ms host gap · Tenant #3 completes via YIELD';
    } else if (state.scenario === 'loop') {
      tsValEl.textContent = '< 2 ms host gap · while(true) parked on YIELD';
    } else {
      tsValEl.textContent = '< 2 ms host gap · ReDoS parked on regex fuel';
    }

    if (comp.schedMode === 'sync-block') {
      if (state.scenario === 'heavy') {
        compValEl.textContent = `${comp.heavyGapMs} ms loop freeze · 0 host ticks`;
        compValEl.classList.add('is-danger');
      } else {
        const ms = state.scenario === 'loop' ? comp.loopStallMs : comp.redosStallMs;
        compValEl.textContent = `${ms} ms stall → call aborted (VM reusable)`;
        compValEl.classList.add('is-danger');
      }
    } else if (comp.schedMode === 'resumable-fuel') {
      compValEl.textContent = 'Resumable fuel ticks host loop (~512 KB / VM)';
      compValEl.classList.remove('is-danger');
    } else if (comp.schedMode === 'os-thread') {
      if (state.scenario === 'heavy') {
        compValEl.textContent = 'Separate OS thread (~3–10 MB / isolate)';
        compValEl.classList.remove('is-danger');
      } else {
        compValEl.textContent = 'TerminateExecution aborts call (no resume)';
        compValEl.classList.add('is-danger');
      }
    }
  };

  const loop = runVisibleLoop(el, (t, dt) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 266);
    const comp = STORE.current();
    state.age = (state.age + dt) % 2.6;

    const splitX = W * 0.5;
    const padX = 14;
    const trackW = splitX - padX * 2 - 22;

    // Divider
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.14)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(splitX, 10);
    ctx.lineTo(splitX, H - 10);
    ctx.stroke();

    // Headers
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('TINYSCRIPT · 1 THREAD', padX, 20);

    const compBlocked = comp.schedMode === 'sync-block';
    ctx.fillStyle = compBlocked ? '#f57c75' : '#faf6ee';
    const compHead = comp.schedMode === 'os-thread'
      ? `${comp.name.toUpperCase()} · OS THREAD`
      : comp.schedMode === 'resumable-fuel'
        ? `${comp.name.toUpperCase()} · FUEL VM`
        : `${comp.name.toUpperCase()} · SYNC EVAL`;
    ctx.fillText(compHead, splitX + padX, 20);

    // --- VISIBLE HOST EVENT LOOP TRACK (HTTP & TIMERS) ---
    const evY = 30;
    const evH = 26;
    const drawEventLoop = (x0, w, frozen, freezeText) => {
      ctx.fillStyle = frozen ? 'rgba(235, 76, 68, 0.16)' : 'rgba(74, 214, 149, 0.10)';
      ctx.strokeStyle = frozen ? 'rgba(245, 124, 117, 0.65)' : 'rgba(74, 214, 149, 0.45)';
      ctx.lineWidth = 1.2;
      ctx.beginPath();
      ctx.roundRect(x0, evY, w, evH, 3);
      ctx.fill();
      ctx.stroke();

      ctx.fillStyle = frozen ? '#f57c75' : '#79d4b2';
      ctx.font = '700 8px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText(frozen ? `HOST LOOP · ${freezeText}` : 'HOST LOOP · HTTP & TIMERS ✓', x0 + 6, evY + 10);

      // Animated heartbeat waveform / incoming HTTP ticks
      const waveY = evY + 19;
      if (frozen) {
        // Flatline red stall bar!
        ctx.strokeStyle = '#f06a62';
        ctx.lineWidth = 1.6;
        ctx.beginPath();
        ctx.moveTo(x0 + 6, waveY);
        ctx.lineTo(x0 + w - 6, waveY);
        ctx.stroke();
      } else {
        for (let k = 0; k < 6; k++) {
          const u = (t * 0.68 + k / 6) % 1;
          const px = x0 + 8 + u * (w - 16);
          drawGlowDot(ctx, px, waveY, 2.0, '#4ad695', 0.95);
        }
      }
    };

    const isSyncHeavy = comp.schedMode === 'sync-block' && state.scenario === 'heavy';
    const isSyncAbortCycle = comp.schedMode === 'sync-block' && state.scenario !== 'heavy' && state.age < 1.35;
    const rightFrozen = isSyncHeavy || isSyncAbortCycle;
    const rightFreezeText = state.scenario === 'heavy'
      ? `FROZEN ${comp.heavyGapMs}ms (0 TICKS)`
      : `STALLED ${state.scenario === 'loop' ? comp.loopStallMs : comp.redosStallMs}ms`;

    drawEventLoop(padX, splitX - padX * 2, false, '');
    drawEventLoop(splitX + padX, splitX - padX * 2, rightFrozen, rightFreezeText);

    // --- 5 TENANT LANES BELOW THE HOST EVENT LOOP ---
    const laneTop = evY + evH + 10;
    const laneCount = 5;
    const laneH = (H - laneTop - 10) / laneCount;
    const rogue = 2; // Tenant #3

    for (let i = 0; i < laneCount; i++) {
      const y = laneTop + i * laneH;
      const midY = y + laneH * 0.5;
      const isRogue = i === rogue;

      // LEFT: tinyscript
      const tx = padX + 20;
      ctx.fillStyle = isRogue ? '#f0db4f' : '#a89986';
      ctx.font = '600 8.5px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText(`t${i + 1}`, padX, midY + 3);

      ctx.fillStyle = isRogue ? 'rgba(240, 219, 79, 0.12)' : 'rgba(241, 230, 210, 0.05)';
      ctx.fillRect(tx, y + 3, trackW, laneH - 6);

      if (isRogue) {
        if (state.scenario === 'heavy') {
          // Segmented fuel slices advancing smoothly to completion!
          const slices = 5;
          const prog = (t * 0.55) % 1;
          const filled = Math.ceil(prog * slices);
          const sliceW = (trackW - (slices - 1) * 4) / slices;
          for (let s = 0; s < filled; s++) {
            ctx.fillStyle = s === filled - 1 ? '#f0db4f' : '#3ca379';
            ctx.fillRect(tx + s * (sliceW + 4), y + 4, sliceW, laneH - 8);
          }
          ctx.fillStyle = '#faf6ee';
          ctx.font = '700 8px ui-monospace, monospace';
          ctx.fillText('SLICE → YIELD → RESUME ✓', tx + 5, midY + 3);
        } else {
          const fuelLeft = Math.max(0, 1 - ((t * 0.9) % 1) * 1.5);
          ctx.fillStyle = fuelLeft > 0.12 ? '#f0db4f' : '#e09f52';
          ctx.fillRect(tx, y + 3, trackW * fuelLeft, laneH - 6);
          if (fuelLeft <= 0.12) {
            ctx.fillStyle = '#f0db4f';
            ctx.font = '700 8px ui-monospace, monospace';
            ctx.fillText(state.scenario === 'loop' ? 'YIELD · PARKED' : 'REGEX FUEL YIELD', tx + 5, midY + 3);
          }
        }
      } else {
        for (let p = 0; p < 3; p++) {
          const u = (t * 0.55 + i * 0.17 + p * 0.33) % 1;
          drawGlowDot(ctx, tx + u * trackW, midY, 2.0, '#4ad695', 0.92);
        }
      }

      // RIGHT: Selected Competitor
      const rx = splitX + padX + 20;
      ctx.fillStyle = rightFrozen ? '#f57c75' : '#a89986';
      ctx.font = '600 8.5px ui-monospace, monospace';
      ctx.fillText(`t${i + 1}`, splitX + padX, midY + 3);

      ctx.fillStyle = rightFrozen ? 'rgba(235, 76, 68, 0.10)' : 'rgba(241, 230, 210, 0.05)';
      ctx.fillRect(rx, y + 3, trackW, laneH - 6);

      if (comp.schedMode === 'resumable-fuel') {
        // djs truthfully slices on fuel without blocking host loop
        if (isRogue) {
          const seg = ((t * 0.55) % 1);
          ctx.fillStyle = comp.accent;
          ctx.fillRect(rx, y + 4, trackW * seg, laneH - 8);
          ctx.fillStyle = '#faf6ee';
          ctx.font = '700 8px ui-monospace, monospace';
          ctx.fillText(state.scenario === 'heavy' ? 'FUEL SLICE · RESUMES' : 'FUEL YIELD · PARKED', rx + 5, midY + 3);
        } else {
          for (let p = 0; p < 2; p++) {
            const u = (t * 0.45 + i * 0.19 + p * 0.5) % 1;
            drawGlowDot(ctx, rx + u * trackW, midY, 1.9, comp.accent, 0.9);
          }
        }
      } else if (comp.schedMode === 'os-thread') {
        if (isRogue) {
          if (state.scenario === 'heavy') {
            const u = (t * 0.55) % 1;
            ctx.fillStyle = 'rgba(122, 162, 247, 0.35)';
            ctx.fillRect(rx, y + 4, trackW * u, laneH - 8);
            ctx.fillStyle = '#d7e3ff';
            ctx.font = '700 8px ui-monospace, monospace';
            ctx.fillText('RUNS ON OS WORKER THREAD', rx + 5, midY + 3);
          } else {
            ctx.fillStyle = 'rgba(235, 76, 68, 0.42)';
            ctx.fillRect(rx, y + 4, trackW, laneH - 8);
            ctx.fillStyle = '#ffe5e3';
            ctx.font = '700 8px ui-monospace, monospace';
            ctx.fillText('TerminateExecution · ABORTED', rx + 5, midY + 3);
          }
        } else {
          for (let p = 0; p < 2; p++) {
            const u = (t * 0.52 + i * 0.17 + p * 0.5) % 1;
            drawGlowDot(ctx, rx + u * trackW, midY, 1.9, comp.accent, 0.9);
          }
        }
      } else {
        // sync-block (quickjs-wasi / QuickJS-ng)
        if (isRogue) {
          if (state.scenario === 'heavy') {
            const fill = (t * 0.42) % 1;
            ctx.fillStyle = 'rgba(235, 76, 68, 0.55)';
            ctx.fillRect(rx, y + 4, trackW * fill, laneH - 8);
            ctx.fillStyle = '#ffe5e3';
            ctx.font = '700 8px ui-monospace, monospace';
            ctx.fillText('evalCode() BLOCKING THREAD…', rx + 5, midY + 3);
          } else if (state.age < 1.35) {
            const fill = Math.min(1, state.age / 1.15);
            ctx.fillStyle = 'rgba(235, 76, 68, 0.55)';
            ctx.fillRect(rx, y + 4, trackW * fill, laneH - 8);
            ctx.fillStyle = '#ffe5e3';
            ctx.font = '700 8px ui-monospace, monospace';
            ctx.fillText('STALLING UNTIL INTERRUPT…', rx + 5, midY + 3);
          } else {
            ctx.fillStyle = 'rgba(224, 159, 82, 0.35)';
            ctx.fillRect(rx, y + 4, trackW, laneH - 8);
            ctx.fillStyle = '#fff0d6';
            ctx.font = '700 8px ui-monospace, monospace';
            ctx.fillText('CALL ABORTED · VM REUSABLE', rx + 5, midY + 3);
          }
        } else if (rightFrozen) {
          ctx.fillStyle = 'rgba(245, 124, 117, 0.55)';
          ctx.fillRect(rx + 4, midY - 1.5, 10, 3);
          ctx.fillStyle = 'rgba(245, 124, 117, 0.72)';
          ctx.font = '600 8px ui-monospace, monospace';
          ctx.fillText('blocked…', rx + 20, midY + 3);
        } else {
          for (let p = 0; p < 2; p++) {
            const u = (t * 0.45 + i * 0.17 + p * 0.5) % 1;
            drawGlowDot(ctx, rx + u * trackW, midY, 1.9, comp.accent, 0.85);
          }
        }
      }
    }
  });

  btns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.scenario = btn.dataset.concAction;
      state.age = 0;
      btns.forEach((b) => {
        const on = b === btn;
        b.setAttribute('aria-pressed', on ? 'true' : 'false');
        b.classList.toggle('is-active', on);
      });
      syncMetrics();
      loop.kick();
    });
  });

  STORE.subscribe(() => {
    syncMetrics();
    loop.kick();
  });
  syncMetrics();
}

// ---------------------------------------------------------------------------
// Exhibit 03: Zero Ambient I/O (Clean Host Protocol — zero wire jargon!)
// ---------------------------------------------------------------------------
function mountSandboxExhibit(el) {
  const state = {
    mode: 'request', // 'request' | 'attack'
    pulseStart: 0,
    manual: false,
  };

  el.innerHTML = `
    <div class="zine-stage__bar">
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-sb-action="request" aria-pressed="true">request("queue.read")</button>
        <button type="button" class="zine-stage__btn zine-stage__btn--warn" data-sb-action="attack" aria-pressed="false">fs.readFile("/etc/passwd")</button>
      </div>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Message-only sandbox perimeter vs competitor host surface"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name">tinyscript</span>
        <strong class="zine-stage__m-val" data-sb-ts>request("queue.read") → host returns rows</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-sb-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-sb-comp>12 WASI imports + preopen FS layer</strong>
      </div>
    </div>
  `;

  const btns = [...el.querySelectorAll('[data-sb-action]')];
  const tsValEl = el.querySelector('[data-sb-ts]');
  const compNameEl = el.querySelector('[data-sb-comp-name]');
  const compValEl = el.querySelector('[data-sb-comp]');
  const canvas = el.querySelector('canvas');

  const syncMetrics = () => {
    const comp = STORE.current();
    compNameEl.textContent = comp.name;
    compValEl.textContent = comp.surfaceLabel;
    if (state.mode === 'attack') {
      tsValEl.textContent = 'BLOCKED · 0 syscalls · 0 WASI imports';
    } else {
      tsValEl.textContent = 'request("queue.read") → host returns rows';
    }
  };

  const loop = runVisibleLoop(el, (t) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 266);
    const comp = STORE.current();

    const activeMode = state.manual ? state.mode : (Math.floor(t / 3.6) % 2 === 0 ? 'request' : 'attack');
    const localT = state.manual ? ((t - state.pulseStart) % 2.4) / 2.4 : (t % 3.6) / 3.6;

    const splitX = W * 0.56;
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.14)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(splitX, 12);
    ctx.lineTo(splitX, H - 12);
    ctx.stroke();

    // --- LEFT: tinyscript armored perimeter + clean binary message gate ---
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('TINYSCRIPT · 0 SYSCALLS · 0 WASI', 14, 22);

    const boxX = 16;
    const boxY = 44;
    const boxW = splitX * 0.43;
    const boxH = H - 72;

    ctx.fillStyle = 'rgba(25, 77, 61, 0.22)';
    ctx.strokeStyle = '#3ca379';
    ctx.lineWidth = 2;
    ctx.beginPath();
    ctx.roundRect(boxX, boxY, boxW, boxH, 6);
    ctx.fill();
    ctx.stroke();

    ctx.fillStyle = '#faf6ee';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText('GUEST SANDBOX', boxX + boxW * 0.5, boxY + 24);
    ctx.fillStyle = '#79d4b2';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(activeMode === 'request' && localT > 0.25 && localT < 0.78 ? 'PAUSED FOR REPLY' : 'PURE MEMORY', boxX + boxW * 0.5, boxY + 40);

    // Host Policy Gate
    const hostX = splitX - 86;
    const hostY = boxY + 22;
    const hostW = 72;
    const hostH = boxH - 44;
    ctx.fillStyle = 'rgba(240, 219, 79, 0.10)';
    ctx.strokeStyle = 'rgba(240, 219, 79, 0.55)';
    ctx.lineWidth = 1.4;
    ctx.beginPath();
    ctx.roundRect(hostX, hostY, hostW, hostH, 5);
    ctx.fill();
    ctx.stroke();
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 9px ui-monospace, monospace';
    ctx.fillText('YOUR', hostX + hostW * 0.5, hostY + 22);
    ctx.fillText('HOST', hostX + hostW * 0.5, hostY + 34);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 7.8px ui-monospace, monospace';
    ctx.fillText('ALLOW / DENY', hostX + hostW * 0.5, hostY + hostH - 12);

    const gateY = boxY + boxH * 0.52;
    const wallX = boxX + boxW;

    ctx.strokeStyle = 'rgba(240, 219, 79, 0.35)';
    ctx.lineWidth = 1.5;
    ctx.setLineDash([4, 4]);
    ctx.beginPath();
    ctx.moveTo(wallX, gateY);
    ctx.lineTo(hostX, gateY);
    ctx.stroke();
    ctx.setLineDash([]);

    if (activeMode === 'request') {
      const outbound = localT < 0.5;
      const u = outbound ? localT * 2 : (localT - 0.5) * 2;
      const px = outbound
        ? (boxX + boxW * 0.5) + u * (hostX + 12 - (boxX + boxW * 0.5))
        : (hostX + 12) - u * (hostX + 12 - (boxX + boxW * 0.5));
      const py = outbound ? gateY - 10 : gateY + 12;
      const color = outbound ? '#f0db4f' : '#4ad695';
      drawGlowDot(ctx, px, py, 3.5, color, 1);

      ctx.fillStyle = color;
      ctx.font = '700 8.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(outbound ? 'queue.read' : 'rows ✓', (wallX + hostX) * 0.5, outbound ? gateY - 22 : gateY + 29);
    } else {
      const hitAt = 0.38;
      const atkY = boxY + boxH * 0.72;
      if (localT < hitAt) {
        const u = localT / hitAt;
        const px = boxX + 20 + u * (wallX - boxX - 24);
        drawGlowDot(ctx, px, atkY, 3.6, '#f06a62', 1);
      } else {
        const bang = Math.min(1, (localT - hitAt) / 0.45);
        ctx.strokeStyle = `rgba(240, 106, 98, ${1 - bang})`;
        ctx.lineWidth = 3;
        ctx.beginPath();
        ctx.moveTo(wallX, atkY - 22);
        ctx.lineTo(wallX, atkY + 22);
        ctx.stroke();

        for (let s = 0; s < 8; s++) {
          const ang = Math.PI * 0.65 + (s / 7) * Math.PI * 0.7;
          const dist = bang * 28;
          drawGlowDot(ctx, wallX + Math.cos(ang) * dist, atkY + Math.sin(ang) * dist, 2 * (1 - bang * 0.6), '#f06a62', 1 - bang);
        }
        ctx.fillStyle = '#f57c75';
        ctx.font = '700 8.8px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText('BLOCKED · NO FS', boxX + boxW * 0.5, atkY - 12);
      }
    }

    // --- RIGHT: Selected Competitor Surface ---
    const rx = splitX + 14;
    const rw = W - rx - 14;
    ctx.fillStyle = '#faf6ee';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(`${comp.name.toUpperCase()} · SURFACE`, rx, 22);

    const ports = comp.surfacePorts;
    const cols = 2;
    const cellW = (rw - 8) / cols;
    const cellH = 34;
    ports.forEach((port, idx) => {
      const col = idx % cols;
      const row = Math.floor(idx / cols);
      const px = rx + col * (cellW + 8);
      const py = 46 + row * (cellH + 8);
      const pulse = activeMode === 'attack' ? 0.55 + 0.45 * Math.sin(t * 7 + idx) : 0.35;
      ctx.fillStyle = activeMode === 'attack'
        ? `rgba(235, 76, 68, ${0.12 + pulse * 0.14})`
        : 'rgba(241, 230, 210, 0.06)';
      ctx.strokeStyle = activeMode === 'attack'
        ? `rgba(245, 124, 117, ${0.45 + pulse * 0.4})`
        : 'rgba(241, 230, 210, 0.16)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.roundRect(px, py, cellW, cellH, 4);
      ctx.fill();
      ctx.stroke();

      ctx.fillStyle = activeMode === 'attack' ? '#ffd6d3' : '#dfd3c0';
      ctx.font = '600 9px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(port, px + cellW * 0.5, py + 20, cellW - 8);
    });

    ctx.fillStyle = activeMode === 'attack' ? '#f57c75' : '#a89986';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(comp.surfaceWarning, rx, H - 20, rw);
  });

  btns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.mode = btn.dataset.sbAction;
      state.manual = true;
      state.pulseStart = performance.now() / 1000;
      btns.forEach((b) => {
        const on = b === btn;
        b.setAttribute('aria-pressed', on ? 'true' : 'false');
        b.classList.toggle('is-active', on);
      });
      syncMetrics();
      loop.kick();
    });
  });

  STORE.subscribe(() => {
    syncMetrics();
    loop.kick();
  });
  syncMetrics();
}

// ---------------------------------------------------------------------------
// Exhibit 04: Three-Lane Execution Visual (Direct WASM + Bytecode vs 1-lane competitor)
// Single toggle: TypeScript vs Plain JS. Shows both Tinyscript lanes racing
// side by side against the selected competitor's single execution lane.
// ---------------------------------------------------------------------------
function mountCompilerExhibit(el) {
  const state = {
    typed: true,
    speedBlend: 1, // smoothly interpolates 1 (TypeScript) <-> 0 (Plain JS)
    p1: 0.15,
    p2: 0.55,
    p3: 0.3,
  };

  // Measured warm medians from data/wasm-host.xml (via XML-generated JSON island)
  const benchRows = {
    calls: requireWASMHost('calls'),
    deadline: requireWASMHost('deadline'),
  };
  state.bench = 'calls';

  el.innerHTML = `
    <div class="zine-stage__bar">
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-cmp-bench="calls" aria-pressed="true">Numeric loop (calls)</button>
        <button type="button" class="zine-stage__btn" data-cmp-bench="deadline" aria-pressed="false">Retry clamp (deadline)</button>
      </div>
      <span class="zine-stage__badge is-boosted" data-cmp-badge></span>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Three execution lanes: tinyscript direct WASM, tinyscript bytecode VM, and selected competitor"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name" data-cmp-ts-name>tinyscript · 2 lanes</span>
        <strong class="zine-stage__m-val" data-cmp-ts></strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-cmp-comp-name></span>
        <strong class="zine-stage__m-val" data-cmp-comp></strong>
      </div>
    </div>
  `;

  const benchBtns = [...el.querySelectorAll('[data-cmp-bench]')];
  const badgeEl = el.querySelector('[data-cmp-badge]');
  const tsNameEl = el.querySelector('[data-cmp-ts-name]');
  const tsValEl = el.querySelector('[data-cmp-ts]');
  const compNameEl = el.querySelector('[data-cmp-comp-name]');
  const compValEl = el.querySelector('[data-cmp-comp]');
  const canvas = el.querySelector('canvas');

  const syncMetrics = () => {
    const comp = STORE.current();
    const row = benchRows[state.bench] || benchRows.calls;
    compNameEl.textContent = `${comp.name} · 1 lane only`;
    tsNameEl.textContent = 'tinyscript · 2 lanes';
    badgeEl.textContent = `${row.file} · ${row.wasmMs.toFixed(2)} ms .wasm · ${row.nativeMs.toFixed(2)} ms VM`;
    tsValEl.textContent = `${row.wasmMs.toFixed(2)} ms standalone .wasm · ${row.nativeMs.toFixed(2)} ms C11 VM`;
    if (comp.id === 'quickjs-wasi') {
      const ratio = Math.round(row.wasiMs / row.wasmMs);
      compValEl.textContent = `${row.wasiMs.toFixed(1)} ms in WASI (${ratio}× slower than .wasm)`;
    } else if (comp.id === 'quickjs-ng') {
      const ratio = Math.round(row.qjsMs / row.wasmMs);
      compValEl.textContent = `${row.qjsMs.toFixed(1)} ms native (${ratio}× slower than .wasm)`;
    } else {
      compValEl.textContent = comp.laneFoot;
    }
  };

  // Draws one horizontal execution lane with crisp connected step pills + racing packets
  const drawLane = (ctx, opts) => {
    const {
      x, y, w, title, tag, steps, accent, phase, packetCount, muted, compact,
    } = opts;

    // Top row: lane title (left) + capability note (right)
    ctx.fillStyle = accent;
    ctx.font = compact ? '700 8px ui-monospace, monospace' : '700 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(title, x, y);

    ctx.fillStyle = muted ? '#9a8c7a' : '#cbbba2';
    ctx.font = compact ? '600 7.5px ui-monospace, monospace' : '600 8px ui-monospace, monospace';
    ctx.textAlign = 'right';
    ctx.fillText(tag, x + w, y, w * 0.56);

    // Step pills row
    const boxY = y + 9;
    const boxH = 34;
    const n = steps.length;
    const arrowGap = compact ? 14 : 22;

    // Weight pill widths by character length so short "TS" pill stays compact and longer labels breathe
    const weights = steps.map((s) => Math.max(4, s.length + 2.5));
    const totalWeight = weights.reduce((a, b) => a + b, 0);
    const usableW = w - arrowGap * (n - 1);

    const boxes = [];
    let cx = x;
    for (let i = 0; i < n; i++) {
      const bw = Math.round((weights[i] / totalWeight) * usableW);
      boxes.push({ x: cx, w: bw, label: steps[i], isFinal: i === n - 1 });
      cx += bw + arrowGap;
    }

    // Connecting segments and arrows strictly between boxes (never behind text)
    const midY = boxY + boxH * 0.5;
    for (let i = 0; i < n - 1; i++) {
      const x1 = boxes[i].x + boxes[i].w + 1;
      const x2 = boxes[i + 1].x - 3;
      ctx.strokeStyle = muted ? 'rgba(241, 230, 210, 0.28)' : `${accent}88`;
      ctx.lineWidth = 1.4;
      ctx.beginPath();
      ctx.moveTo(x1, midY);
      ctx.lineTo(x2 - 2, midY);
      ctx.stroke();

      ctx.fillStyle = muted ? 'rgba(241, 230, 210, 0.42)' : `${accent}cc`;
      ctx.beginPath();
      ctx.moveTo(x2, midY);
      ctx.lineTo(x2 - 5, midY - 3);
      ctx.lineTo(x2 - 5, midY + 3);
      ctx.closePath();
      ctx.fill();
    }

    // Draw each stage pill
    boxes.forEach((b, idx) => {
      const highlight = b.isFinal && !muted;
      ctx.fillStyle = highlight
        ? `${accent}24`
        : muted
          ? 'rgba(241, 230, 210, 0.05)'
          : 'rgba(241, 230, 210, 0.07)';
      ctx.strokeStyle = highlight
        ? accent
        : idx === 0 && !muted
          ? `${accent}88`
          : muted
            ? 'rgba(241, 230, 210, 0.18)'
            : 'rgba(241, 230, 210, 0.22)';
      ctx.lineWidth = highlight ? 1.5 : 1;
      ctx.beginPath();
      ctx.roundRect(b.x, boxY, b.w, boxH, 4);
      ctx.fill();
      ctx.stroke();

      ctx.fillStyle = highlight ? accent : muted ? '#cbbba2' : '#faf6ee';
      ctx.font = highlight
        ? (compact ? '700 8px ui-monospace, monospace' : '700 8.8px ui-monospace, monospace')
        : (compact ? '600 7.8px ui-monospace, monospace' : '600 8.5px ui-monospace, monospace');
      ctx.textAlign = 'center';
      ctx.fillText(b.label, b.x + b.w * 0.5, midY + 3, b.w - 8);
    });

    // Racing execution packets gliding along the bottom rail of the lane
    const trackY = boxY + boxH + 6;
    ctx.fillStyle = 'rgba(241, 230, 210, 0.07)';
    ctx.fillRect(x, trackY - 1.5, w, 3);
    for (let k = 0; k < packetCount; k++) {
      const u = (phase + k / packetCount) % 1;
      const px = x + 6 + u * (w - 12);
      drawGlowDot(ctx, px, trackY, muted ? 1.9 : 2.3, accent, muted ? 0.78 : 0.96);
    }
  };

  const loop = runVisibleLoop(el, (_t, dt) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 266);
    const comp = STORE.current();
    const compact = W < 410;

    // Lane 1 (Direct WASM) runs fastest; Lane 2 (Bytecode) is zero-JIT portable.
    const isDeadline = state.bench === 'deadline';
    const s1 = isDeadline ? 0.82 : 0.72;
    const s2 = isDeadline ? 0.52 : 0.48;
    const s3 = comp.laneSpeed * 0.55;
    if (!REDUCED) {
      state.p1 = (state.p1 + dt * s1) % 1;
      state.p2 = (state.p2 + dt * s2) % 1;
      state.p3 = (state.p3 + dt * s3) % 1;
    }

    const pad = 14;
    const laneW = W - pad * 2;
    const srcLabel = 'TS / JS';

    // Lane 1: Direct WASM -> Machine code
    drawLane(ctx, {
      x: pad,
      y: 22,
      w: laneW,
      title: '1 · DIRECT WASM',
      tag: '0 WASI · host protocol only',
      steps: [srcLabel, '.wasm', compact ? 'Node / Wasmtime' : 'Node / Wasmtime / Browser', 'Machine code'],
      accent: '#f0db4f',
      phase: state.p1,
      packetCount: 4,
      muted: false,
      compact,
    });

    // Lane 2: Embedded Bytecode -> tinyscript VM
    drawLane(ctx, {
      x: pad,
      y: 102,
      w: laneW,
      title: '2 · BYTECODE',
      tag: 'servers · mobile · no JIT',
      steps: [srcLabel, 'Bytecode', 'tinyscript VM'],
      accent: '#4ad695',
      phase: state.p2,
      packetCount: 3,
      muted: false,
      compact,
    });

    // Divider separating tinyscript's 2 lanes from competitor's 1 lane
    const divY = 171;
    ctx.save();
    ctx.setLineDash([4, 4]);
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.18)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(pad, divY);
    ctx.lineTo(W - pad, divY);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.restore();

    // Lane 3: Selected Competitor (1 lane only)
    drawLane(ctx, {
      x: pad,
      y: 194,
      w: laneW,
      title: `${comp.name.toUpperCase()} · 1 LANE ONLY`,
      tag: comp.laneTag,
      steps: comp.laneSteps,
      accent: comp.accent,
      phase: state.p3,
      packetCount: 2,
      muted: true,
      compact,
    });
  });

  benchBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.bench = btn.dataset.cmpBench;
      benchBtns.forEach((b) => {
        const on = b === btn;
        b.setAttribute('aria-pressed', on ? 'true' : 'false');
        b.classList.toggle('is-active', on);
      });
      syncMetrics();
      loop.kick();
    });
  });

  STORE.subscribe(() => {
    syncMetrics();
    loop.kick();
  });
  syncMetrics();
}

// ---------------------------------------------------------------------------
// 4. Scroll Choreography, Sticky Rail Progress & Card Spotlights
// ---------------------------------------------------------------------------
function initChoreography() {
  document.querySelectorAll('[data-spotlight]').forEach((el) => {
    el.addEventListener('pointermove', (e) => {
      const r = el.getBoundingClientRect();
      el.style.setProperty('--mx', `${e.clientX - r.left}px`);
      el.style.setProperty('--my', `${e.clientY - r.top}px`);
    }, { passive: true });
  });

  const reveals = [...document.querySelectorAll('.zine-reveal')];
  if (REDUCED || !('IntersectionObserver' in window)) {
    reveals.forEach((el) => el.classList.add('is-shown'));
  } else {
    const io = new IntersectionObserver((entries) => {
      for (const entry of entries) {
        if (!entry.isIntersecting) continue;
        entry.target.classList.add('is-shown');
        io.unobserve(entry.target);
      }
    }, { threshold: 0.06, rootMargin: '0px 0px -24px 0px' });
    reveals.forEach((el) => io.observe(el));
  }

  const guarantees = document.querySelector('.zine-guarantees');
  const railFill = document.querySelector('.zine-rail__progress-fill');
  if (guarantees && railFill) {
    const syncProgress = () => {
      const r = guarantees.getBoundingClientRect();
      const span = Math.max(1, r.height - innerHeight * 0.65);
      const pct = Math.min(1, Math.max(0, (-r.top + innerHeight * 0.2) / span));
      railFill.style.transform = `scaleY(${pct.toFixed(3)})`;
    };
    syncProgress();
    addEventListener('scroll', syncProgress, { passive: true });
    addEventListener('resize', syncProgress, { passive: true });
  }
}

// ---------------------------------------------------------------------------
// Mount everything
// ---------------------------------------------------------------------------
initHeroShader();
initChoreography();

const MOUNTERS = {
  'home-obelisk': mountObeliskExhibit,
  'home-concurrency': mountConcurrencyExhibit,
  'home-sandbox': mountSandboxExhibit,
  'home-compiler': mountCompilerExhibit,
};

document.querySelectorAll('.zine-stage[data-exhibit]').forEach((el) => {
  const fn = MOUNTERS[el.dataset.exhibit];
  if (fn) fn(el);
});
