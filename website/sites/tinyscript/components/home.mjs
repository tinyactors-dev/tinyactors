// Interactive choreography for the homepage (/):
// 1. Real rigged SVG presence ants (ant.svg + ant.mjs high-speed camera gait)
//    encased in amber tiles over the Signal Yellow hero grid, waking & hibernating
// 2. Global competitor store (quickjs-wasi default, djs, V8 isolates, QuickJS-ng)
// 3. Four 2x HiDPI truthful interactive exhibits (Memory/Offload, Scheduler+Event Loop, Sandbox, Compiler)
// 4. Scroll reveals, sticky-rail progress fill, and cursor-tracked card spotlights

import { makeAnt, advance, BODY, CENTER } from './ant.mjs';

const REDUCED = matchMedia('(prefers-reduced-motion: reduce)').matches;

// ---------------------------------------------------------------------------
// Empirically verified competitor profiles (quickjs-wasi@3.7.1 measured live)
// ---------------------------------------------------------------------------
const COMPETITORS = {
  'quickjs-wasi': {
    id: 'quickjs-wasi',
    name: 'quickjs-wasi',
    accent: '#e09f52',
    kibPerSession: 1344, // 1,376,256 B (~1.31 MiB) linear memory per VM
    canOffload: true,
    offloadRawKiB: 1344, // 1,376,284 B (~1.31 MiB raw snapshot)
    offloadGzKiB: 107.3, // 109,831 B (~107 KiB gzipped snapshot, build-tied)
    offloadNote: 'build-tied VM snapshots',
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
    kibPerSession: 512, // ~512 KiB per WASM sandbox instance
    canOffload: true,
    offloadRawKiB: 512,
    offloadGzKiB: 96,
    offloadNote: 'WASM arena snapshots',
    schedMode: 'resumable-fuel',
    heavyGapMs: 2,
    loopStallMs: 2,
    redosStallMs: 2,
    surfaceLabel: 'WASM sandbox · skips Intl & Temporal',
    surfacePorts: ['wasm_mem', 'host_fn', 'no_intl', 'no_temporal'],
    surfaceWarning: '79.3% test262 · WASM-only, no native C11',
    laneTag: 'no standalone .wasm lane',
    laneSteps: ['JS', 'Bytecode', 'Rust interpreter'],
    laneSpeed: 0.36,
    laneFoot: 'Rust interpreter only · no direct .wasm',
  },
  isolates: {
    id: 'isolates',
    name: 'V8 isolates',
    accent: '#7aa2f7',
    kibPerSession: 3072, // ~3 MB+ floor per isolate before JIT cache
    canOffload: false,
    offloadRawKiB: 0,
    offloadGzKiB: 0,
    offloadNote: 'no portable live session offload',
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
    kibPerSession: 120, // ~120 KiB per JSRuntime + JSContext
    canOffload: false,
    offloadRawKiB: 0,
    offloadGzKiB: 0,
    offloadNote: 'no portable live session offload',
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
// Exhibit 01: Memory Density & Offload from RAM
// Backed directly by measured 10- and 100-session runs in examples/session-memory/results.xml.
// Both sides multiply per-session application data by session count honestly:
//   RAM(N, D)     = base + N * (idlePerSession + D * heapMultiplier)
//   Offload(N, D) = N * (offloadFixed + D * offloadMultiplier)
// ---------------------------------------------------------------------------
function mountMemoryExhibit(el) {
  const dataNode = el.querySelector('[data-session-memory]');
  const dataset = dataNode ? JSON.parse(dataNode.textContent) : null;

  const fallbackModels = {
    tinyscript: {
      id: 'tinyscript', name: 'tinyscript', measured: true, canOffload: true,
      baseKiB: 563.69, idleKiB: 0.45, heapMultiplier: 8.24,
      offloadFixedKiB: 0.45, offloadRawMultiplier: 2.49,
      offloadGzFixedKiB: 0.19, offloadGzMultiplier: 0.47,
      offloadNote: 'session-only offload',
      runs: {},
    },
    'quickjs-wasi': {
      id: 'quickjs-wasi', name: 'quickjs-wasi', measured: true, canOffload: true,
      baseKiB: 0, idleKiB: 1344, heapMultiplier: 3.80,
      offloadFixedKiB: 1344, offloadRawMultiplier: 3.80,
      offloadGzFixedKiB: 112.06, offloadGzMultiplier: 0.68,
      offloadNote: 'build-tied linear-memory VM snapshots',
      runs: {},
    },
    djs: {
      id: 'djs', name: 'djs', measured: true, canOffload: true,
      baseKiB: 0, idleKiB: 576, heapMultiplier: 4.29,
      offloadFixedKiB: 3.77, offloadRawMultiplier: 0.74,
      offloadGzFixedKiB: 1.88, offloadGzMultiplier: 0.09,
      offloadNote: 'portable run snapshots',
      runs: {},
    },
    'quickjs-ng': {
      id: 'quickjs-ng', name: 'QuickJS-ng', measured: true, canOffload: false,
      baseKiB: 0, idleKiB: 181.82, heapMultiplier: 3.71,
      offloadFixedKiB: 0, offloadRawMultiplier: 0,
      offloadGzFixedKiB: 0, offloadGzMultiplier: 0,
      offloadNote: 'no portable live session offload',
      runs: {},
    },
    isolates: {
      id: 'isolates', name: 'V8 isolates', measured: false, canOffload: false,
      baseKiB: 0, idleKiB: 3072, heapMultiplier: 3.80,
      offloadFixedKiB: 0, offloadRawMultiplier: 0,
      offloadGzFixedKiB: 0, offloadGzMultiplier: 0,
      offloadNote: 'no portable live session offload',
      runs: {},
    },
  };

  const getModel = (id) => (dataset && dataset.engines && dataset.engines[id]) || fallbackModels[id];
  const counts = [10, 100, 1000, 10000, 50000];
  const dataStopsKiB = [0, 5, 50, 500, 5120]; // 0 KB (idle), 5 KB, 50 KB, 500 KB, 5 MB per session
  const dataLabels = ['0 KB', '5 KB', '50 KB', '500 KB', '5 MB'];

  const state = {
    idx: 2, // 1,000 sessions default
    dataIdx: 2, // 50 KB per session default (50 MB total app data)
    offloaded: false,
    tsProg: 0,
    compProg: 0,
    flashTS: 0,
  };

  el.innerHTML = `
    <div class="zine-stage__bar zine-stage__bar--mem">
      <div class="zine-stage__sliders">
        <label class="zine-stage__slider-wrap">
          <span class="zine-stage__label">Sessions</span>
          <input class="zine-stage__slider" data-mem-sessions type="range" min="0" max="4" step="1" value="2" aria-label="Concurrent sessions count">
          <strong class="zine-stage__count" data-mem-count>1,000</strong>
        </label>
        <label class="zine-stage__slider-wrap">
          <span class="zine-stage__label">Data / sess</span>
          <input class="zine-stage__slider" data-mem-data type="range" min="0" max="4" step="1" value="2" aria-label="Mutable application data per session">
          <strong class="zine-stage__count zine-stage__count--sm" data-mem-data-label>50 KB</strong>
        </label>
      </div>
      <button type="button" class="zine-stage__btn" data-mem-offload aria-pressed="false">Offload from RAM</button>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Measured per-session RAM and offload comparison between tinyscript and selected competitor"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name">tinyscript</span>
        <strong class="zine-stage__m-val" data-mem-ts>403 MB RAM</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-mem-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-mem-comp>1.46 GB RAM</strong>
      </div>
    </div>
    <div class="zine-stage__evidence" data-mem-evidence></div>
  `;

  const sessionSlider = el.querySelector('[data-mem-sessions]');
  const dataSlider = el.querySelector('[data-mem-data]');
  const countEl = el.querySelector('[data-mem-count]');
  const dataLabelEl = el.querySelector('[data-mem-data-label]');
  const offloadBtn = el.querySelector('[data-mem-offload]');
  const tsValEl = el.querySelector('[data-mem-ts]');
  const compNameEl = el.querySelector('[data-mem-comp-name]');
  const compValEl = el.querySelector('[data-mem-comp]');
  const evidenceEl = el.querySelector('[data-mem-evidence]');
  const canvas = el.querySelector('canvas');

  const computeTiming = () => {
    const n = counts[state.idx];
    const dataPerSessKiB = dataStopsKiB[state.dataIdx];
    const totalDataKiB = n * dataPerSessKiB;
    const compUI = STORE.current();
    const ts = getModel('tinyscript');
    const comp = getModel(compUI.id);

    // Check if slider lands on an exact measured scenario from data/session-memory.xml
    let exactScenario = null;
    if (n === 100 && dataPerSessKiB === 0) exactScenario = 'idle-100';
    else if (n === 100 && dataPerSessKiB === 50) exactScenario = '5mb-100';
    else if (n === 10 && dataPerSessKiB === 500) exactScenario = '5mb-10';

    const tsExact = exactScenario && ts.runs && ts.runs[exactScenario];
    const compExact = exactScenario && comp.runs && comp.runs[exactScenario];

    const tsFullKiB = tsExact
      ? (tsExact.baseBytes + tsExact.liveBytes) / 1024
      : ts.baseKiB + n * (ts.idleKiB + dataPerSessKiB * ts.heapMultiplier);
    const compFullKiB = compExact
      ? (compExact.baseBytes + compExact.liveBytes) / 1024
      : comp.baseKiB + n * (comp.idleKiB + dataPerSessKiB * comp.heapMultiplier);

    const tsBytesKiB = tsExact
      ? tsExact.offloadRawBytes / 1024
      : n * (ts.offloadFixedKiB + dataPerSessKiB * ts.offloadRawMultiplier);
    const tsGzKiB = tsExact
      ? tsExact.offloadGzBytes / 1024
      : n * (ts.offloadGzFixedKiB + dataPerSessKiB * ts.offloadGzMultiplier);

    const compBytesKiB = comp.canOffload
      ? (compExact
        ? compExact.offloadRawBytes / 1024
        : n * (comp.offloadFixedKiB + dataPerSessKiB * comp.offloadRawMultiplier))
      : 0;
    const compGzKiB = comp.canOffload
      ? (compExact
        ? compExact.offloadGzBytes / 1024
        : n * (comp.offloadGzFixedKiB + dataPerSessKiB * comp.offloadGzMultiplier))
      : 0;

    const maxKiB = Math.max(tsBytesKiB, compBytesKiB, 64);
    const targetKiBps = maxKiB / 3.8;
    const stepsMBps = [1, 2, 5, 10, 25, 50, 100, 250, 500, 1024, 2048, 3072, 4096, 8192, 16384, 32768];
    const targetMBps = targetKiBps / 1024;
    let chosenMBps = stepsMBps[stepsMBps.length - 1];
    for (const s of stepsMBps) {
      if (s >= targetMBps * 0.85) {
        chosenMBps = s;
        break;
      }
    }
    const bwKiBps = chosenMBps * 1024;
    const bwLabel = chosenMBps >= 1024
      ? `${(chosenMBps / 1024).toFixed(chosenMBps % 1024 === 0 ? 0 : 1)} GB/s`
      : `${chosenMBps} MB/s`;
    const tsSec = tsBytesKiB / bwKiBps;
    const compSec = comp.canOffload ? (compBytesKiB / bwKiBps) : 0;
    return {
      n, dataPerSessKiB, totalDataKiB, ts, comp, compUI, exactScenario,
      tsFullKiB, compFullKiB, tsBytesKiB, tsGzKiB, compBytesKiB, compGzKiB,
      bwKiBps, bwLabel, tsSec, compSec,
    };
  };

  const fmtDuration = (sec) => {
    if (sec < 0.001) return '< 1 ms';
    if (sec < 0.1) return `${(sec * 1000).toFixed(1)} ms`;
    if (sec < 1) return `${Math.round(sec * 1000)} ms`;
    return `${sec.toFixed(2)} s`;
  };

  const fmtKiBShort = (kib) => {
    if (kib < 1) return `${Math.round(kib * 1024)} B`;
    return fmtBytes(kib);
  };

  const syncMetrics = () => {
    const {
      n, dataPerSessKiB, totalDataKiB, ts, comp, exactScenario,
      tsFullKiB, compFullKiB, tsBytesKiB, tsGzKiB, compBytesKiB, compGzKiB,
      tsSec, compSec,
    } = computeTiming();
    const ramCeilingKiB = 16 * 1024 * 1024;
    const tsOom = !state.offloaded && tsFullKiB > ramCeilingKiB;
    const compOom = (!state.offloaded || !comp.canOffload) && compFullKiB > ramCeilingKiB;

    countEl.textContent = n.toLocaleString('en-US');
    dataLabelEl.textContent = dataLabels[state.dataIdx];
    compNameEl.textContent = comp.name;

    if (state.offloaded) {
      const tsDone = state.tsProg >= 0.999;
      const tsPct = Math.round(state.tsProg * 100);
      tsValEl.textContent = tsDone
        ? `0 B sess RAM · ${fmtBytes(tsBytesKiB)} raw (${fmtBytes(tsGzKiB)} gz) · ${fmtDuration(tsSec)}`
        : `Draining ${fmtBytes(tsBytesKiB)} · ${tsPct}% (${(state.tsProg * tsSec).toFixed(1)}s / ${tsSec.toFixed(1)}s)`;
      tsValEl.classList.toggle('is-danger', false);

      if (comp.canOffload) {
        const done = state.compProg >= 0.999;
        const pct = Math.round(state.compProg * 100);
        compValEl.textContent = done
          ? `0 B RAM · ${fmtBytes(compBytesKiB)} raw (${fmtBytes(compGzKiB)} gz) · ${fmtDuration(compSec)}`
          : `Draining ${fmtBytes(compBytesKiB)} · ${pct}% (${(state.compProg * compSec).toFixed(1)}s / ${compSec.toFixed(1)}s)`;
        compValEl.classList.toggle('is-danger', compBytesKiB > 4 * 1024 * 1024 || !done);
      } else {
        compValEl.textContent = `${fmtBytes(compFullKiB)} stuck in RAM${compOom ? ' · OOM!' : ''}`;
        compValEl.classList.toggle('is-danger', true);
      }
    } else {
      const tsRestoring = state.tsProg > 0.001;
      const compRestoring = comp.canOffload && state.compProg > 0.001;
      if (tsRestoring) {
        const pct = Math.round((1 - state.tsProg) * 100);
        tsValEl.textContent = `Restoring ${fmtBytes(tsBytesKiB)} · ${pct}% (${((1 - state.tsProg) * tsSec).toFixed(1)}s / ${tsSec.toFixed(1)}s)`;
        tsValEl.classList.toggle('is-danger', false);
      } else {
        const detail = dataPerSessKiB === 0
          ? `${fmtKiBShort(ts.idleKiB)}/sess + ${fmtBytes(ts.baseKiB)} base`
          : `${fmtKiBShort(ts.idleKiB)}/sess + ${ts.heapMultiplier.toFixed(1)}× data`;
        tsValEl.textContent = `${fmtBytes(tsFullKiB)} RAM (${detail})${tsOom ? ' · OOM!' : ''}`;
        tsValEl.classList.toggle('is-danger', tsOom);
      }
      if (compRestoring) {
        const pct = Math.round((1 - state.compProg) * 100);
        compValEl.textContent = `Restoring ${fmtBytes(compBytesKiB)} · ${pct}% (${((1 - state.compProg) * compSec).toFixed(1)}s / ${compSec.toFixed(1)}s)`;
        compValEl.classList.add('is-danger');
      } else {
        const detail = dataPerSessKiB === 0
          ? `${fmtKiBShort(comp.idleKiB)}/sess`
          : `${fmtKiBShort(comp.idleKiB)}/sess + ${comp.heapMultiplier.toFixed(1)}× data`;
        compValEl.textContent = `${fmtBytes(compFullKiB)} RAM (${detail})${compOom ? ' · OOM!' : ''}`;
        compValEl.classList.toggle('is-danger', compOom);
      }
    }

    // Transparent measured evidence strip directly from data/session-memory.xml
    const run100 = ts.runs && ts.runs['5mb-100'];
    const run10 = ts.runs && ts.runs['5mb-10'];
    const c100 = comp.runs && comp.runs['5mb-100'];
    const c10 = comp.runs && comp.runs['5mb-10'];
    const badge = exactScenario
      ? `<span class="zine-stage__ev-badge">Exact measured run</span> `
      : '';
    if (comp.measured && run100 && run10 && c100 && c10) {
      evidenceEl.innerHTML = `${badge}<strong>Measured (~5 MB mutated order JSON):</strong> `
        + `100 × 50 KB → tinyscript ${fmtBytes((run100.baseBytes + run100.liveBytes) / 1024)} (${fmtBytes(run100.offloadRawBytes / 1024)} offload) vs ${comp.name} ${fmtBytes(c100.liveBytes / 1024)}`
        + ` · 10 × 500 KB → tinyscript ${fmtBytes((run10.baseBytes + run10.liveBytes) / 1024)} vs ${comp.name} ${fmtBytes(c10.liveBytes / 1024)}.`;
    } else {
      evidenceEl.innerHTML = `${badge}<strong>Basis:</strong> tinyscript measured at 10 &amp; 100 mutating sessions (~5 MB JSON); ${comp.name} uses published ~3 MiB/isolate baseline + 3.8× heap estimate.`;
    }
  };

  const loop = runVisibleLoop(el, (t, dt) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 266);
    const {
      n, dataPerSessKiB, totalDataKiB, ts, comp, compUI,
      tsFullKiB, compFullKiB, tsBytesKiB, compBytesKiB, bwLabel, tsSec, compSec,
    } = computeTiming();

    const target = state.offloaded ? 1 : 0;
    const stepLinear = (cur, dur) => {
      if (REDUCED || dur <= 0.004) return target;
      const step = dt / dur;
      if (cur < target) return Math.min(target, cur + step);
      if (cur > target) return Math.max(target, cur - step);
      return cur;
    };

    const prevTS = state.tsProg;
    const prevComp = state.compProg;
    state.tsProg = stepLinear(state.tsProg, tsSec);
    state.compProg = comp.canOffload ? stepLinear(state.compProg, compSec) : 0;
    if (state.flashTS > 0) state.flashTS = Math.max(0, state.flashTS - dt * 1.4);

    if (Math.abs(state.tsProg - prevTS) > 0.0001 || Math.abs(state.compProg - prevComp) > 0.0001) {
      syncMetrics();
    }

    const ramCeilingKiB = 16 * 1024 * 1024;
    const tsRAM = ts.baseKiB + Math.max(0, tsFullKiB - ts.baseKiB) * (1 - state.tsProg);
    const compRAM = comp.canOffload ? compFullKiB * (1 - state.compProg) : compFullKiB;

    const ceilingY = H * 0.32;
    const floorY = H * 0.78;
    const availH = floorY - ceilingY;
    const toH = (kib) => {
      if (kib <= 64) return 8;
      const ratio = kib / ramCeilingKiB;
      if (ratio <= 1) return 10 + Math.pow(ratio, 0.42) * availH;
      return availH + Math.min(H * 0.19, Math.log10(ratio) * 30 + 12);
    };

    const tsH = toH(tsRAM);
    const compH = toH(compRAM);
    const tsOom = tsRAM > ramCeilingKiB;
    const compOom = compRAM > ramCeilingKiB;
    const anyOom = tsOom || compOom;

    // Top bar: total live application data (left) + shared transfer bandwidth (right)
    ctx.fillStyle = '#cbbba2';
    ctx.font = '700 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    const dataHeader = totalDataKiB === 0
      ? `${n.toLocaleString('en-US')} IDLE SESSIONS · 0 B APP DATA`
      : `${n.toLocaleString('en-US')} × ${dataLabels[state.dataIdx]} = ${fmtBytes(totalDataKiB)} APP DATA`;
    ctx.fillText(dataHeader, 14, 18);

    ctx.fillStyle = '#a89986';
    ctx.textAlign = 'right';
    ctx.fillText(`BANDWIDTH · ${bwLabel}`, W - 14, 18);

    // Divider between tinyscript half and competitor half
    const midX = W * 0.5;
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.12)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(midX, 24);
    ctx.lineTo(midX, H - 12);
    ctx.stroke();

    // 16 GB RAM ceiling
    ctx.save();
    ctx.setLineDash([5, 5]);
    ctx.strokeStyle = anyOom ? 'rgba(235, 92, 85, 0.75)' : 'rgba(241, 230, 210, 0.22)';
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    ctx.moveTo(14, ceilingY);
    ctx.lineTo(W - 14, ceilingY);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = anyOom ? '#f57c75' : '#a89986';
    ctx.font = '700 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('16 GB RAM CEILING', 14, ceilingY - 6);
    ctx.restore();

    // --- LEFT HALF: tinyscript RAM + session-only STORAGE ---
    const tsX = W * 0.15;
    const tsStoreX = W * 0.37;
    const storeY = floorY - 6;

    const tsTopC = tsOom ? '#f06a62' : '#f0db4f';
    const tsLeftC = tsOom ? '#b53a35' : '#257d5c';
    const tsRightC = tsOom ? '#7d2320' : '#194d3d';
    drawIsoBox(ctx, tsX, floorY, 32, 16, Math.max(8, tsH), tsTopC, tsLeftC, tsRightC, 1);

    const tsInFlight = state.tsProg > 0.001 && state.tsProg < 0.999;
    const tsLayers = state.tsProg > 0.05 ? Math.min(7, Math.max(1, Math.round(state.tsProg * (1 + Math.log10(Math.max(10, tsBytesKiB)))))) : 1;
    const tsStoredKiB = tsBytesKiB * state.tsProg;
    const tsPulse = state.flashTS > 0 ? state.flashTS : (tsInFlight ? 0.55 + 0.35 * Math.sin(t * 7) : (state.tsProg > 0.5 ? 0.25 : 0));
    drawStorageStack(
      ctx, tsStoreX, storeY,
      tsLayers,
      'STORAGE',
      state.tsProg > 0.02 ? fmtBytes(tsStoredKiB) : '0 B',
      '#79d4b2', '#257d5c', '#194d3d',
      state.tsProg > 0.02, tsPulse,
    );

    const tsStepH = tsLayers > 4 ? 7.5 : 9.5;
    const tsBadgeY = Math.max(36, storeY - (tsLayers - 1) * tsStepH - 36);
    if (state.tsProg >= 0.999) {
      const glow = 0.22 + state.flashTS * 0.55;
      ctx.fillStyle = `rgba(74, 214, 149, ${glow})`;
      ctx.strokeStyle = '#4ad695';
      ctx.lineWidth = 1.1;
      ctx.beginPath();
      ctx.roundRect(tsStoreX - 44, tsBadgeY - 9, 88, 17, 3);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#e5fff2';
      ctx.font = '700 8px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(`DONE · ${fmtDuration(tsSec)}`, tsStoreX, tsBadgeY + 2.5);

      ctx.fillStyle = '#79d4b2';
      ctx.font = '600 8px ui-monospace, monospace';
      ctx.fillText(`${fmtKiBShort(ts.offloadFixedKiB)}/sess hdr`, tsStoreX, storeY + 37);
    } else if (!state.offloaded && state.tsProg <= 0.001 && comp.canOffload && state.compProg > 0.001) {
      const glow = 0.22 + state.flashTS * 0.55;
      ctx.fillStyle = `rgba(74, 214, 149, ${glow})`;
      ctx.strokeStyle = '#4ad695';
      ctx.lineWidth = 1.1;
      ctx.beginPath();
      ctx.roundRect(tsStoreX - 50, tsBadgeY - 9, 100, 17, 3);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#e5fff2';
      ctx.font = '700 8px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(`AWAKE · ${fmtDuration(tsSec)}`, tsStoreX, tsBadgeY + 2.5);
    } else if (tsInFlight) {
      const p0 = [tsX + 20, floorY - Math.max(10, tsH * 0.5)];
      const p1 = [(tsX + tsStoreX) * 0.5, floorY - 58];
      const p2 = [tsStoreX - 16, storeY - 12];
      ctx.strokeStyle = 'rgba(240, 219, 79, 0.55)';
      ctx.lineWidth = 1.8;
      ctx.beginPath();
      ctx.moveTo(p0[0], p0[1]);
      ctx.quadraticCurveTo(p1[0], p1[1], p2[0], p2[1]);
      ctx.stroke();
      for (let k = 0; k < 3; k++) {
        const rawU = (t * 1.3 + k * 0.33) % 1;
        const u = state.offloaded ? rawU : (1 - rawU);
        const [px, py] = quadBezier(p0, p1, p2, u);
        drawGlowDot(ctx, px, py, 2.5, '#f0db4f', 1);
      }
    }

    if (tsOom) {
      const alarm = 0.55 + 0.45 * Math.sin(t * 7);
      const badgeY = Math.max(36, floorY - tsH - 16);
      ctx.fillStyle = `rgba(235, 76, 68, ${0.24 + alarm * 0.2})`;
      ctx.strokeStyle = `rgba(245, 124, 117, ${0.7 + alarm * 0.3})`;
      ctx.lineWidth = 1.2;
      ctx.beginPath();
      ctx.roundRect(tsX - 48, badgeY - 11, 96, 18, 3);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#ffe5e3';
      ctx.font = '700 8.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(`OOM · ${fmtBytes(tsRAM)}`, tsX, badgeY + 1);
    } else if (tsRAM > 64) {
      ctx.fillStyle = '#f0db4f';
      ctx.font = '700 9px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(fmtBytes(tsRAM), tsX, floorY - tsH - 8);
    }

    ctx.fillStyle = tsOom ? '#f57c75' : '#f0db4f';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText('TINYSCRIPT', tsX, floorY + 28);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(
      state.tsProg > 0.99 ? '0 B sess RAM' : `${fmtKiBShort(ts.idleKiB)}/sess idle`,
      tsX,
      floorY + 40,
    );

    // --- RIGHT HALF: Competitor RAM + snapshot transfer ---
    const compX = W * 0.65;
    const compStoreX = W * 0.87;
    const compTopC = compOom ? '#f06a62' : compUI.accent;
    const compLeftC = compOom ? '#b53a35' : '#6c5a49';
    const compRightC = compOom ? '#7d2320' : '#4a3d32';

    drawIsoBox(ctx, compX, floorY, 34, 16, Math.max(8, compH), compTopC, compLeftC, compRightC, 1);

    if (comp.canOffload) {
      const compStoredKiB = compBytesKiB * state.compProg;
      const inFlight = state.compProg > 0.001 && state.compProg < 0.999;
      const stackLayers = state.compProg > 0.05 ? Math.min(8, Math.max(1, Math.round(state.compProg * (1 + Math.log10(Math.max(10, compBytesKiB)))))) : 1;
      drawStorageStack(
        ctx, compStoreX, storeY,
        stackLayers,
        'STORAGE',
        state.compProg > 0.02 ? fmtBytes(compStoredKiB) : '0 B',
        '#f2a65a', '#b55635', '#78321e',
        state.compProg > 0.02, inFlight ? 0.6 + 0.4 * Math.sin(t * 7) : 0.2,
      );

      if (inFlight) {
        const p0 = [compX + 20, floorY - Math.max(12, compH * 0.5)];
        const p1 = [(compX + compStoreX) * 0.5, floorY - 72];
        const p2 = [compStoreX - 16, storeY - 22];
        ctx.strokeStyle = 'rgba(242, 166, 90, 0.48)';
        ctx.lineWidth = 2.6;
        ctx.beginPath();
        ctx.moveTo(p0[0], p0[1]);
        ctx.quadraticCurveTo(p1[0], p1[1], p2[0], p2[1]);
        ctx.stroke();

        for (let k = 0; k < 5; k++) {
          const rawU = (t * 0.72 + k * 0.2) % 1;
          const u = state.offloaded ? rawU : (1 - rawU);
          const [px, py] = quadBezier(p0, p1, p2, u);
          ctx.fillStyle = '#f2a65a';
          ctx.fillRect(px - 5, py - 4, 10, 8);
          ctx.strokeStyle = '#120d09';
          ctx.lineWidth = 0.8;
          ctx.strokeRect(px - 5, py - 4, 10, 8);
        }

        const elapsed = state.offloaded ? (state.compProg * compSec) : ((1 - state.compProg) * compSec);
        const pct = Math.round((state.offloaded ? state.compProg : (1 - state.compProg)) * 100);
        const badgeText = `${state.offloaded ? 'SAVING' : 'WAKING'} ${elapsed.toFixed(1)}s / ${compSec.toFixed(1)}s (${pct}%)`;
        ctx.font = '700 8.2px ui-monospace, monospace';
        const bw = Math.max(120, Math.ceil(ctx.measureText(badgeText).width) + 16);
        const bx = Math.min(W - bw * 0.5 - 10, Math.max(midX + bw * 0.5 + 8, (compX + compStoreX) * 0.5));
        const by = 46;
        ctx.fillStyle = 'rgba(242, 166, 90, 0.22)';
        ctx.strokeStyle = '#f2a65a';
        ctx.lineWidth = 1.2;
        ctx.beginPath();
        ctx.roundRect(bx - bw * 0.5, by - 11, bw, 19, 3);
        ctx.fill();
        ctx.stroke();
        ctx.fillStyle = '#fff0d6';
        ctx.textAlign = 'center';
        ctx.fillText(badgeText, bx, by + 1);
      } else if (state.compProg >= 0.999) {
        const stepH = stackLayers > 4 ? 7.5 : 9.5;
        const bx = compStoreX;
        const by = Math.max(36, storeY - (stackLayers - 1) * stepH - 36);
        ctx.fillStyle = 'rgba(242, 166, 90, 0.18)';
        ctx.strokeStyle = '#f2a65a';
        ctx.lineWidth = 1.1;
        ctx.beginPath();
        ctx.roundRect(bx - 44, by - 9, 88, 17, 3);
        ctx.fill();
        ctx.stroke();
        ctx.fillStyle = '#ffe5c2';
        ctx.font = '700 8px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText(`DONE · ${fmtDuration(compSec)}`, bx, by + 2.5);
      }
    } else {
      ctx.fillStyle = state.offloaded ? 'rgba(235, 76, 68, 0.16)' : 'rgba(241, 230, 210, 0.05)';
      ctx.strokeStyle = state.offloaded ? 'rgba(245, 124, 117, 0.55)' : 'rgba(241, 230, 210, 0.15)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.roundRect(compStoreX - 38, storeY - 26, 76, 38, 4);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = state.offloaded ? '#f57c75' : '#8a7d6c';
      ctx.font = '700 8px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText('NO LIVE', compStoreX, storeY - 9);
      ctx.fillText('OFFLOAD', compStoreX, storeY + 3);
    }

    if (compOom) {
      const alarm = 0.55 + 0.45 * Math.sin(t * 7);
      const badgeY = Math.max(36, floorY - compH - 16);
      ctx.fillStyle = `rgba(235, 76, 68, ${0.24 + alarm * 0.2})`;
      ctx.strokeStyle = `rgba(245, 124, 117, ${0.7 + alarm * 0.3})`;
      ctx.lineWidth = 1.2;
      ctx.beginPath();
      ctx.roundRect(compX - 48, badgeY - 11, 96, 18, 3);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#ffe5e3';
      ctx.font = '700 8.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(`OOM · ${fmtBytes(compRAM)}`, compX, badgeY + 1);
    } else if (compRAM > 64) {
      ctx.fillStyle = '#faf6ee';
      ctx.font = '700 9px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(fmtBytes(compRAM), compX, floorY - compH - 8);
    }

    ctx.fillStyle = compOom ? '#f57c75' : '#faf6ee';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText(comp.name.toUpperCase(), compX, floorY + 28);
    ctx.fillStyle = '#a89986';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(
      state.compProg > 0.99 && comp.canOffload ? '0 B RAM · offloaded' : `${fmtKiBShort(comp.idleKiB)}/sess idle`,
      compX,
      floorY + 40,
    );
  });

  const snapIfSettled = () => {
    if (state.offloaded) {
      state.tsProg = 1;
      state.compProg = getModel(STORE.current().id).canOffload ? 1 : 0;
    } else {
      state.tsProg = 0;
      state.compProg = 0;
    }
    syncMetrics();
    loop.kick();
  };

  sessionSlider.addEventListener('input', () => {
    state.idx = Number(sessionSlider.value);
    snapIfSettled();
  });

  dataSlider.addEventListener('input', () => {
    state.dataIdx = Number(dataSlider.value);
    snapIfSettled();
  });

  offloadBtn.addEventListener('click', () => {
    state.offloaded = !state.offloaded;
    state.flashTS = 1;
    offloadBtn.setAttribute('aria-pressed', state.offloaded ? 'true' : 'false');
    offloadBtn.classList.toggle('is-active', state.offloaded);
    offloadBtn.textContent = state.offloaded ? 'Restore to RAM' : 'Offload from RAM';
    syncMetrics();
    loop.kick();
  });

  STORE.subscribe(() => {
    snapIfSettled();
  });
  syncMetrics();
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

  el.innerHTML = `
    <div class="zine-stage__bar">
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-cmp-typed="true" aria-pressed="true">TypeScript</button>
        <button type="button" class="zine-stage__btn" data-cmp-typed="false" aria-pressed="false">Plain JS</button>
      </div>
      <span class="zine-stage__badge" data-cmp-badge>shipping.ts · 0.69 ms (−46% CPU)</span>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Three execution lanes: tinyscript direct WASM, tinyscript bytecode VM, and selected competitor"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name" data-cmp-ts-name>tinyscript · 2 lanes</span>
        <strong class="zine-stage__m-val" data-cmp-ts>0.69 ms (−46% CPU) · WASM &amp; bytecode</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-cmp-comp-name>quickjs-wasi · 1 lane only</span>
        <strong class="zine-stage__m-val" data-cmp-comp>Interpreter inside WASM · ignores TS types</strong>
      </div>
    </div>
  `;

  const typedBtns = [...el.querySelectorAll('[data-cmp-typed]')];
  const badgeEl = el.querySelector('[data-cmp-badge]');
  const tsNameEl = el.querySelector('[data-cmp-ts-name]');
  const tsValEl = el.querySelector('[data-cmp-ts]');
  const compNameEl = el.querySelector('[data-cmp-comp-name]');
  const compValEl = el.querySelector('[data-cmp-comp]');
  const canvas = el.querySelector('canvas');

  const syncMetrics = () => {
    const comp = STORE.current();
    compNameEl.textContent = `${comp.name} · 1 lane only`;
    compValEl.textContent = comp.laneFoot;
    tsNameEl.textContent = state.typed ? 'tinyscript · 2 lanes (typed)' : 'tinyscript · 2 lanes (JS)';
    if (state.typed) {
      badgeEl.textContent = 'shipping.ts · 0.69 ms (−46% CPU)';
      badgeEl.classList.add('is-boosted');
      tsValEl.textContent = '0.69 ms (−46% CPU) · WASM & bytecode';
    } else {
      badgeEl.textContent = 'shipping.js · 1.02 ms baseline';
      badgeEl.classList.remove('is-boosted');
      tsValEl.textContent = '1.02 ms · direct WASM + embedded VM';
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

    // Smoothly adjust Tinyscript packet velocities when toggling TypeScript <-> Plain JS
    const targetBlend = state.typed ? 1 : 0;
    state.speedBlend += (targetBlend - state.speedBlend) * Math.min(1, dt * 7);
    const boost = state.speedBlend;

    // Lane 1 (Direct WASM) & Lane 2 (Bytecode) accelerate ~1.5x in TypeScript mode;
    // Competitor lane speed stays completely constant (ignores TS types).
    const s1 = 0.42 + boost * 0.34;
    const s2 = 0.32 + boost * 0.25;
    const s3 = comp.laneSpeed * 0.55;
    if (!REDUCED) {
      state.p1 = (state.p1 + dt * s1) % 1;
      state.p2 = (state.p2 + dt * s2) % 1;
      state.p3 = (state.p3 + dt * s3) % 1;
    }

    const pad = 14;
    const laneW = W - pad * 2;
    const srcLabel = state.typed ? 'TS' : 'JS';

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
      packetCount: state.typed ? 4 : 3,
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
      packetCount: state.typed ? 3 : 2,
      muted: false,
      compact,
    });

    // Divider separating Tinyscript's 2 lanes from competitor's 1 lane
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
    const compSteps = state.typed
      ? ['JS (types stripped)', ...comp.laneSteps.slice(1)]
      : comp.laneSteps;
    drawLane(ctx, {
      x: pad,
      y: 194,
      w: laneW,
      title: `${comp.name.toUpperCase()} · 1 LANE ONLY`,
      tag: comp.laneTag,
      steps: compact && state.typed ? ['JS only', ...comp.laneSteps.slice(1)] : compSteps,
      accent: comp.accent,
      phase: state.p3,
      packetCount: 2,
      muted: true,
      compact,
    });
  });

  typedBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.typed = btn.dataset.cmpTyped === 'true';
      typedBtns.forEach((b) => {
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
  'home-memory': mountMemoryExhibit,
  'home-concurrency': mountConcurrencyExhibit,
  'home-sandbox': mountSandboxExhibit,
  'home-compiler': mountCompilerExhibit,
};

document.querySelectorAll('.zine-stage[data-exhibit]').forEach((el) => {
  const fn = MOUNTERS[el.dataset.exhibit];
  if (fn) fn(el);
});
