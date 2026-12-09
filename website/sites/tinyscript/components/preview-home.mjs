// Interactive choreography for /preview/home/:
// 1. Cursor-reactive WebGL fragment shader over the ant-yellow hero grid (IO-paused)
// 2. Global competitor store (quickjs-wasi default, djs, V8 isolates, QuickJS-ng)
// 3. Four 2x HiDPI visceral interactive exhibits (Memory, Concurrency, Sandbox, Compiler)
// 4. Scroll reveals, sticky-rail progress fill, and cursor-tracked card spotlights

const REDUCED = matchMedia('(prefers-reduced-motion: reduce)').matches;

// ---------------------------------------------------------------------------
// Measured competitor profiles (matched to research/competitors.xml & /compare/)
// ---------------------------------------------------------------------------
const COMPETITORS = {
  'quickjs-wasi': {
    id: 'quickjs-wasi',
    name: 'quickjs-wasi',
    short: 'quickjs-wasi',
    accent: '#e09f52',
    accentRGB: [0.878, 0.624, 0.322],
    kibPerSession: 1229, // ~1.2 MB linear memory per WASI sandbox
    ramNote: '~1.2 MB WASI linear memory per sandbox',
    stallMode: 'wasi-abort',
    stallLabel: 'Stalls host, aborts with InternalError',
    stallBadge: 'INTERNAL ERROR · STATE LOST',
    surfaceLabel: '12 WASI imports + preopen FS layer',
    surfaceCount: 12,
    surfacePorts: ['fd_read', 'fd_write', 'path_open', 'clock_time', 'random_get', 'environ'],
    surfaceWarning: 'Requires WASI host shims & capability mapping',
    pipelineLabel: 'JS → QuickJS bytecode → WASI interpreter',
    pipelineSpeedNote: '10–100× slower on module loops (double-interpreted)',
    pipelineFactor: 0.24,
  },
  djs: {
    id: 'djs',
    name: 'djs',
    short: 'djs',
    accent: '#d97a4b',
    accentRGB: [0.851, 0.478, 0.294],
    kibPerSession: 512,
    ramNote: '~512 KiB per WASM sandbox instance',
    stallMode: 'vm-abort',
    stallLabel: 'Fuel exhaustion aborts entire sandbox call',
    stallBadge: 'ABORTED · CANNOT RESUME',
    surfaceLabel: 'WASM sandbox · no Intl, Temporal or Annex B',
    surfaceCount: 4,
    surfacePorts: ['wasm_mem', 'host_fn', 'no_intl', 'no_temporal'],
    surfaceWarning: '79.3% full test262; WASM-only, no native C11',
    pipelineLabel: 'JS → Rust WASM VM (no native C11 target)',
    pipelineSpeedNote: 'Up to 2.7× slower on real npm packages',
    pipelineFactor: 0.42,
  },
  isolates: {
    id: 'isolates',
    name: 'V8 isolates',
    short: 'V8 isolates',
    accent: '#7aa2f7',
    accentRGB: [0.478, 0.635, 0.969],
    kibPerSession: 3072, // ~3 MB base floor before JIT code cache
    ramNote: '~3 MB+ floor per isolate + JIT code cache',
    stallMode: 'thread-kill',
    stallLabel: 'Pins OS thread; TerminateExecution tears down isolate',
    stallBadge: 'ISOLATE TERMINATED',
    surfaceLabel: 'C++ embedder API · "not a security boundary"',
    surfaceCount: 9,
    surfacePorts: ['jit_rwx', 'cpp_bind', 'heap_ptr', 'os_thread', 'gc_stop', 'shared_proc'],
    surfaceWarning: 'V8 docs: isolates are not a security boundary',
    pipelineLabel: 'JS → Ignition → Sparkplug → Maglev → TurboFan',
    pipelineSpeedNote: 'Peak JIT throughput; forbids iOS / RWX-locked hosts',
    pipelineFactor: 0.92,
  },
  'quickjs-ng': {
    id: 'quickjs-ng',
    name: 'QuickJS-ng',
    short: 'QuickJS-ng',
    accent: '#b48ead',
    accentRGB: [0.706, 0.557, 0.678],
    kibPerSession: 120,
    ramNote: '~120 KiB per JSRuntime + JSContext',
    stallMode: 'c-interrupt',
    stallLabel: 'Interrupt throws unresumable error on C stack',
    stallBadge: 'THROWN · C STACK UNWOUND',
    surfaceLabel: 'Native C11 · optional libc / POSIX stdlib',
    surfaceCount: 6,
    surfacePorts: ['libc_malloc', 'std_open', 'os_exec', 'c_reentry', 'no_temporal', 'no_intl'],
    surfaceWarning: 'Caller must strip std/os; C stack cannot park',
    pipelineLabel: 'JS → QuickJS bytecode (native C only, no WASM AOT)',
    pipelineSpeedNote: '1.6–7.3× slower on 18/18 microbenchmarks',
    pipelineFactor: 0.52,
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
// 1. Hero WebGL Fragment Shader (cursor-reactive contours, IO-paused)
// ---------------------------------------------------------------------------
function initHeroShader() {
  const canvas = document.querySelector('#preview-hero-shader');
  if (!canvas) return;
  const hero = canvas.closest('.zine-hero');
  const gl = canvas.getContext('webgl', { alpha: true, antialias: true, powerPreference: 'low-power' });
  if (!gl) return;

  const vsSrc = 'attribute vec2 p; void main(){ gl_Position = vec4(p, 0.0, 1.0); }';
  const fsSrc = `
    precision mediump float;
    uniform vec2 u_res;
    uniform float u_time;
    uniform vec2 u_mouse;
    void main() {
      vec2 uv = gl_FragCoord.xy / u_res;
      vec2 p = uv * 2.0 - 1.0;
      p.x *= u_res.x / max(u_res.y, 1.0);
      float t = u_time * 0.42;
      vec2 m = (u_mouse - 0.5) * 0.55;

      // Two coupled interference wave sources + subtle isometric flow lines
      float d1 = length(p - vec2(-0.72 + m.x * 0.4, 0.14 + m.y * 0.35));
      float d2 = length(p - vec2( 0.78 - m.x * 0.3, -0.18 - m.y * 0.35));
      float w1 = sin(d1 * 13.5 - t * 2.1) * exp(-d1 * 0.72);
      float w2 = sin(d2 * 12.0 - t * 1.7) * exp(-d2 * 0.68);
      float iso = sin((p.x * 0.866 + p.y * 0.5) * 14.0 - t * 0.9) *
                  sin((p.x * 0.866 - p.y * 0.5) * 14.0 + t * 0.7);
      float field = w1 + w2 + iso * 0.18;

      float contour = smoothstep(0.68, 0.96, abs(sin(field * 5.2)));
      float shimmer = smoothstep(0.32, 1.0, field * 0.5 + 0.5);

      vec3 cPine   = vec3(0.098, 0.302, 0.239);
      vec3 cGold   = vec3(0.996, 0.949, 0.620);
      vec3 cInk    = vec3(0.071, 0.051, 0.035);
      vec3 col = mix(cPine, cInk, 0.18 * contour);
      col = mix(col, cGold, shimmer * 0.34);

      float vignette = smoothstep(0.0, 0.14, uv.y) * smoothstep(1.0, 0.80, uv.y);
      float alpha = (0.035 + 0.125 * contour + 0.05 * shimmer) * vignette;
      gl_FragColor = vec4(col, alpha);
    }
  `;

  const compile = (type, src) => {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, src);
    gl.compileShader(shader);
    return shader;
  };
  const prog = gl.createProgram();
  gl.attachShader(prog, compile(gl.VERTEX_SHADER, vsSrc));
  gl.attachShader(prog, compile(gl.FRAGMENT_SHADER, fsSrc));
  gl.linkProgram(prog);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) return;
  gl.useProgram(prog);

  const buf = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, buf);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
  const loc = gl.getAttribLocation(prog, 'p');
  gl.enableVertexAttribArray(loc);
  gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);

  const uRes = gl.getUniformLocation(prog, 'u_res');
  const uTime = gl.getUniformLocation(prog, 'u_time');
  const uMouse = gl.getUniformLocation(prog, 'u_mouse');

  let mx = 0.55;
  let my = 0.45;
  let visible = true;
  let raf = 0;

  const resize = () => {
    const dpr = Math.min(devicePixelRatio || 1, 2);
    const w = Math.max(1, Math.round(canvas.clientWidth * dpr));
    const h = Math.max(1, Math.round(canvas.clientHeight * dpr));
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
    }
    gl.viewport(0, 0, w, h);
  };
  resize();
  addEventListener('resize', resize, { passive: true });

  hero?.addEventListener('pointermove', (e) => {
    const r = canvas.getBoundingClientRect();
    mx = (e.clientX - r.left) / Math.max(r.width, 1);
    my = 1 - (e.clientY - r.top) / Math.max(r.height, 1);
  }, { passive: true });

  const render = (now) => {
    raf = 0;
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.uniform2f(uRes, canvas.width, canvas.height);
    gl.uniform1f(uTime, REDUCED ? 1.8 : now * 0.001);
    gl.uniform2f(uMouse, mx, my);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    if (!REDUCED && visible) raf = requestAnimationFrame(render);
  };

  if ('IntersectionObserver' in window && hero) {
    const io = new IntersectionObserver((entries) => {
      visible = entries.some((e) => e.isIntersecting);
      if (visible && !raf && !REDUCED) raf = requestAnimationFrame(render);
    }, { threshold: 0.01 });
    io.observe(hero);
  }
  raf = requestAnimationFrame(render);
}

// ---------------------------------------------------------------------------
// Shared 2D Canvas Primitives (2x HiDPI, isometric slabs, glowing packets)
// ---------------------------------------------------------------------------
function prepCanvas(cv, fallbackW = 540, fallbackH = 270) {
  const dpr = Math.min(devicePixelRatio || 1, 2);
  const W = Math.max(240, Math.round(cv.clientWidth || fallbackW));
  const H = Math.max(180, Math.round(cv.clientHeight || fallbackH));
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
  if (kib < 1024) return `${Math.round(kib)} KB`;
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
  const g = ctx.createRadialGradient(x, y, 0.5, x, y, r * 3.4);
  g.addColorStop(0, color);
  g.addColorStop(0.42, `${color}88`);
  g.addColorStop(1, `${color}00`);
  ctx.fillStyle = g;
  ctx.beginPath();
  ctx.arc(x, y, r * 3.4, 0, Math.PI * 2);
  ctx.fill();
  ctx.fillStyle = '#fff9d6';
  ctx.beginPath();
  ctx.arc(x, y, r, 0, Math.PI * 2);
  ctx.fill();
  ctx.restore();
}

function drawDatabase(ctx, sx, sy, stored, pulse, active) {
  ctx.save();
  ctx.strokeStyle = `rgba(240, 219, 79, ${0.18 + pulse * 0.48})`;
  ctx.lineWidth = 1.4;
  ctx.beginPath();
  ctx.ellipse(sx, sy + 14, 24 + pulse * 6, 9 + pulse * 2.5, 0, 0, Math.PI * 2);
  ctx.stroke();

  for (let layer = 0; layer < 3; layer++) {
    const ly = sy + 6 - layer * 10;
    const lit = active || layer === 0;
    drawIsoBox(
      ctx, sx, ly, 19, 11, 6,
      lit ? '#3e5449' : '#26211c',
      lit ? '#1f3b30' : '#1b1713',
      lit ? '#14261e' : '#130f0c',
      1,
    );
    ctx.strokeStyle = active ? `rgba(240, 219, 79, ${0.42 + pulse * 0.45})` : 'rgba(95, 174, 143, 0.28)';
    ctx.lineWidth = 0.9;
    ctx.beginPath();
    ctx.moveTo(sx - 17, ly - 1);
    ctx.lineTo(sx, ly + 4.5);
    ctx.lineTo(sx + 17, ly - 1);
    ctx.stroke();
  }
  ctx.fillStyle = active ? '#f0db4f' : '#a89986';
  ctx.font = '700 9px ui-monospace, monospace';
  ctx.textAlign = 'center';
  ctx.fillText('STORAGE', sx, sy - 27);
  ctx.fillStyle = '#cbbba2';
  ctx.font = '600 8.5px ui-monospace, monospace';
  ctx.fillText(stored > 0 ? `${stored.toLocaleString()} CBOR` : '0 parked', sx, sy + 30);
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

  // Always draw an initial frame immediately so screenshots and reduced-motion look crisp
  drawFn(1.2, 0.016);
  return { kick };
}

// ---------------------------------------------------------------------------
// Exhibit 01: Memory Density & Hibernation (2.5D Isometric RAM Slabs)
// ---------------------------------------------------------------------------
function mountMemoryExhibit(el) {
  const counts = [100, 1000, 10000, 50000, 100000];
  const state = {
    idx: 2, // 10,000 default
    hibernated: false,
    hibProg: 0,
    compHeight: 0,
    tsHeight: 0,
    packets: [],
  };

  el.innerHTML = `
    <div class="zine-stage__bar">
      <label class="zine-stage__slider-wrap">
        <span class="zine-stage__label">Idle sessions</span>
        <input class="zine-stage__slider" type="range" min="0" max="4" step="1" value="2" aria-label="Idle sessions count">
        <strong class="zine-stage__count" data-mem-count>10,000</strong>
      </label>
      <button type="button" class="zine-stage__btn" data-mem-hibernate aria-pressed="false">Hibernate to CBOR</button>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Isometric memory comparison between tinyscript and selected competitor"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name">tinyscript</span>
        <strong class="zine-stage__m-val" data-mem-ts>11 MB</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-mem-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-mem-comp>12.0 GB</strong>
      </div>
    </div>
  `;

  const slider = el.querySelector('.zine-stage__slider');
  const countEl = el.querySelector('[data-mem-count]');
  const hibBtn = el.querySelector('[data-mem-hibernate]');
  const tsValEl = el.querySelector('[data-mem-ts]');
  const compNameEl = el.querySelector('[data-mem-comp-name]');
  const compValEl = el.querySelector('[data-mem-comp]');
  const canvas = el.querySelector('canvas');

  const syncMetrics = () => {
    const n = counts[state.idx];
    const comp = STORE.current();
    const tsKib = state.hibernated ? 37 : 37 + n * 1.1;
    const compKib = n * comp.kibPerSession;
    const oom = compKib > 16 * 1024 * 1024;
    countEl.textContent = n.toLocaleString('en-US');
    tsValEl.textContent = state.hibernated ? '37 KB (+ 0 B idle)' : fmtBytes(tsKib);
    compNameEl.textContent = comp.name;
    compValEl.textContent = `${fmtBytes(compKib)}${oom ? ' · OOM!' : ''}`;
    compValEl.classList.toggle('is-danger', oom);
  };

  const loop = runVisibleLoop(el, (t, dt) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 260);
    const n = counts[state.idx];
    const comp = STORE.current();

    // Smoothly interpolate hibernation & slab heights
    const targetHib = state.hibernated ? 1 : 0;
    state.hibProg += (targetHib - state.hibProg) * Math.min(1, dt * 6.5);

    const ramCeilingKiB = 16 * 1024 * 1024; // 16 GB server RAM line
    const tsKib = 37 + n * 1.1 * (1 - state.hibProg);
    const compKib = n * comp.kibPerSession;

    // Log-compressed visual height so 10 MB vs 16 GB vs 300 GB reads dramatically
    const ceilingY = H * 0.34;
    const floorY = H * 0.82;
    const availH = floorY - ceilingY;
    const toH = (kib) => {
      if (kib <= 64) return 8;
      const ratio = kib / ramCeilingKiB;
      if (ratio <= 1) return 10 + Math.pow(ratio, 0.42) * availH;
      return availH + Math.min(H * 0.22, Math.log10(ratio) * 34 + 14);
    };
    const targetTSH = toH(tsKib);
    const targetCompH = toH(compKib);
    state.tsHeight += (targetTSH - state.tsHeight) * Math.min(1, dt * 7);
    state.compHeight += (targetCompH - state.compHeight) * Math.min(1, dt * 7);

    // Subtle isometric grid background
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.05)';
    ctx.lineWidth = 1;
    for (let x = 24; x < W; x += 36) {
      ctx.beginPath();
      ctx.moveTo(x, 0);
      ctx.lineTo(x, H);
      ctx.stroke();
    }

    // 16 GB Server RAM ceiling line
    const oom = compKib > ramCeilingKiB;
    ctx.save();
    ctx.setLineDash([5, 5]);
    ctx.strokeStyle = oom ? 'rgba(235, 92, 85, 0.72)' : 'rgba(241, 230, 210, 0.25)';
    ctx.lineWidth = 1.25;
    ctx.beginPath();
    ctx.moveTo(18, ceilingY);
    ctx.lineTo(W - 18, ceilingY);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = oom ? '#f57c75' : '#a89986';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('16 GB SERVER RAM CEILING', 22, ceilingY - 7);
    ctx.restore();

    // Left lane: tinyscript (isometric emerald/yellow slab + storage cylinder)
    const tsX = W * 0.22;
    const dbX = W * 0.44;
    const dbY = floorY - 12;

    // Draw tinyscript shared 37 KiB base + glowing session cells
    drawIsoBox(ctx, tsX, floorY, 44, 20, Math.max(8, state.tsHeight), '#f0db4f', '#257d5c', '#194d3d', 1);
    const visibleCells = Math.min(24, Math.max(3, Math.round((state.idx + 1) * 5 * (1 - state.hibProg * 0.85))));
    for (let i = 0; i < visibleCells; i++) {
      const col = i % 6;
      const row = Math.floor(i / 6);
      const pulse = 0.55 + 0.45 * Math.sin(t * 3 + i * 0.7);
      const cx = tsX - 25 + col * 9.5;
      const cy = floorY - state.tsHeight + 3 + row * 4.2;
      ctx.fillStyle = `rgba(255, 249, 214, ${pulse * (1 - state.hibProg * 0.7)})`;
      ctx.fillRect(cx, cy, 4.5, 2.4);
    }

    // Hibernation CBOR stream -> DATABASE cylinder
    const dbPulse = state.hibProg > 0.08 ? 0.5 + 0.5 * Math.sin(t * 5) : 0;
    drawDatabase(ctx, dbX, dbY, state.hibernated ? n : 0, dbPulse, state.hibProg > 0.2);

    if (state.hibProg > 0.04) {
      const p0 = [tsX + 26, floorY - Math.max(10, state.tsHeight * 0.5)];
      const p1 = [(tsX + dbX) * 0.5, floorY - 62];
      const p2 = [dbX - 18, dbY - 12];
      ctx.strokeStyle = `rgba(240, 219, 79, ${0.32 * state.hibProg})`;
      ctx.lineWidth = 1.4;
      ctx.beginPath();
      ctx.moveTo(p0[0], p0[1]);
      ctx.quadraticCurveTo(p1[0], p1[1], p2[0], p2[1]);
      ctx.stroke();

      for (let k = 0; k < 5; k++) {
        const u = (t * 0.85 + k * 0.2) % 1;
        const [px, py] = quadBezier(p0, p1, p2, u);
        drawGlowDot(ctx, px, py, 2.4, '#f0db4f', state.hibProg);
      }
    }

    // Labels under tinyscript
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 10.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText('TINYSCRIPT', tsX, floorY + 28);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 9.5px ui-monospace, monospace';
    ctx.fillText(state.hibernated ? '0 B idle RAM' : '~1 KB / session', tsX, floorY + 41);

    // Right lane: Selected Competitor towering slab
    const compX = W * 0.76;
    const topC = oom ? '#f06a62' : comp.accent;
    const leftC = oom ? '#b53a35' : '#6c5a49';
    const rightC = oom ? '#7d2320' : '#4a3d32';
    drawIsoBox(ctx, compX, floorY, 50, 22, Math.max(12, state.compHeight), topC, leftC, rightC, 1);

    // OOM pulsing warning halo if above 16 GB ceiling
    if (oom) {
      const alarm = 0.55 + 0.45 * Math.sin(t * 7);
      const badgeY = Math.max(22, floorY - state.compHeight - 16);
      ctx.save();
      ctx.fillStyle = `rgba(235, 76, 68, ${0.22 + alarm * 0.22})`;
      ctx.strokeStyle = `rgba(245, 124, 117, ${0.65 + alarm * 0.35})`;
      ctx.lineWidth = 1.2;
      ctx.beginPath();
      ctx.roundRect(compX - 56, badgeY - 12, 112, 20, 3);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#ffe5e3';
      ctx.font = '700 9.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(`OOM · ${fmtBytes(compKib)}`, compX, badgeY + 1.5);
      ctx.restore();
    } else {
      ctx.fillStyle = '#faf6ee';
      ctx.font = '700 10px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(fmtBytes(compKib), compX, floorY - state.compHeight - 10);
    }

    ctx.fillStyle = oom ? '#f57c75' : '#faf6ee';
    ctx.font = '700 10.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText(comp.name.toUpperCase(), compX, floorY + 28);
    ctx.fillStyle = '#a89986';
    ctx.font = '600 9.5px ui-monospace, monospace';
    ctx.fillText(`${fmtBytes(comp.kibPerSession)} / session`, compX, floorY + 41);
  });

  slider.addEventListener('input', () => {
    state.idx = Number(slider.value);
    syncMetrics();
    loop.kick();
  });

  hibBtn.addEventListener('click', () => {
    state.hibernated = !state.hibernated;
    hibBtn.setAttribute('aria-pressed', state.hibernated ? 'true' : 'false');
    hibBtn.classList.toggle('is-active', state.hibernated);
    hibBtn.textContent = state.hibernated ? 'Wake sessions' : 'Hibernate to CBOR';
    syncMetrics();
    loop.kick();
  });

  STORE.subscribe(() => {
    syncMetrics();
    loop.kick();
  });
  syncMetrics();
}

// ---------------------------------------------------------------------------
// Exhibit 02: Cooperative Fuel Pausing & Zero Stalls (Dual-lane scheduler)
// ---------------------------------------------------------------------------
function mountConcurrencyExhibit(el) {
  const state = {
    attack: 'none', // 'none' | 'loop' | 'redos'
    attackAge: 0,
  };

  el.innerHTML = `
    <div class="zine-stage__bar">
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn zine-stage__btn--warn" data-conc-action="loop" aria-pressed="false">Inject while(true)</button>
        <button type="button" class="zine-stage__btn zine-stage__btn--warn" data-conc-action="redos" aria-pressed="false">Trigger ReDoS</button>
        <button type="button" class="zine-stage__btn" data-conc-action="none" aria-pressed="true">Normal traffic</button>
      </div>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Cooperative fuel multiplexing vs competitor thread stall"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name">tinyscript · 7 other tenants</span>
        <strong class="zine-stage__m-val" data-conc-ts>0 ms stall · YIELD parked</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-conc-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-conc-comp>Healthy</strong>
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
    if (state.attack === 'none') {
      tsValEl.textContent = '8 tenants · 1 thread · 0 ms';
      compValEl.textContent = 'Healthy (idle traffic)';
      compValEl.classList.remove('is-danger');
    } else {
      const label = state.attack === 'loop' ? 'while(true)' : 'ReDoS /(a+)+$/';
      tsValEl.textContent = `Tenant #3 YIELD · 7 others 0 ms`;
      compValEl.textContent = `${label} → ${comp.stallBadge}`;
      compValEl.classList.add('is-danger');
    }
  };

  const loop = runVisibleLoop(el, (t, dt) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 260);
    const comp = STORE.current();
    if (state.attack !== 'none') state.attackAge = Math.min(4, state.attackAge + dt);
    else state.attackAge = 0;

    const splitX = W * 0.5;
    const padX = 16;
    const laneTop = 36;
    const laneCount = 8;
    const laneH = (H - laneTop - 16) / laneCount;

    // Divider line
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.14)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(splitX, 10);
    ctx.lineTo(splitX, H - 10);
    ctx.stroke();

    // Left header: tinyscript
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('TINYSCRIPT · 1 THREAD · FUEL SLICE', padX, 22);

    // Right header: Competitor
    ctx.fillStyle = state.attack !== 'none' ? '#f57c75' : '#faf6ee';
    ctx.fillText(`${comp.name.toUpperCase()} · ${state.attack !== 'none' ? 'BLOCKED' : 'HOST THREAD'}`, splitX + padX, 22);

    const trackW = splitX - padX * 2 - 26;
    const rogue = 2; // Tenant #3 (0-indexed 2)

    for (let i = 0; i < laneCount; i++) {
      const y = laneTop + i * laneH;
      const midY = y + laneH * 0.5;
      const isRogue = state.attack !== 'none' && i === rogue;

      // --- LEFT: tinyscript ---
      ctx.fillStyle = isRogue ? '#f0db4f' : '#a89986';
      ctx.font = '600 9px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText(`t${i + 1}`, padX, midY + 3);

      const tx = padX + 22;
      ctx.fillStyle = isRogue ? 'rgba(240, 219, 79, 0.14)' : 'rgba(241, 230, 210, 0.06)';
      ctx.fillRect(tx, y + 3, trackW, laneH - 6);

      if (isRogue) {
        // Fuel bar draining to 0 then flashing clean YIELD badge
        const cycle = (t * 0.9) % 1;
        const fuelLeft = Math.max(0, 1 - cycle * 1.45);
        ctx.fillStyle = fuelLeft > 0.15 ? '#f0db4f' : '#e09f52';
        ctx.fillRect(tx, y + 3, trackW * fuelLeft, laneH - 6);

        ctx.fillStyle = '#120d09';
        if (fuelLeft <= 0.08) {
          ctx.fillStyle = '#f0db4f';
          ctx.font = '700 8.5px ui-monospace, monospace';
          ctx.fillText(state.attack === 'loop' ? 'YIELD · PARKED' : 'REGEX YIELD', tx + 6, midY + 3);
        }
      } else {
        // Healthy emerald frames streaming smoothly with ZERO stall!
        for (let p = 0; p < 3; p++) {
          const u = (t * 0.55 + i * 0.13 + p * 0.33) % 1;
          const px = tx + u * trackW;
          drawGlowDot(ctx, px, midY, 2.2, '#4ad695', 0.95);
        }
      }

      // --- RIGHT: Competitor ---
      const rx = splitX + padX + 22;
      ctx.fillStyle = state.attack !== 'none' ? '#f57c75' : '#a89986';
      ctx.font = '600 9px ui-monospace, monospace';
      ctx.fillText(`t${i + 1}`, splitX + padX, midY + 3);

      const stalled = state.attack !== 'none';
      ctx.fillStyle = stalled ? 'rgba(235, 76, 68, 0.12)' : 'rgba(241, 230, 210, 0.06)';
      ctx.fillRect(rx, y + 3, trackW, laneH - 6);

      if (!stalled) {
        for (let p = 0; p < 2; p++) {
          const u = (t * 0.42 + i * 0.17 + p * 0.5) % 1;
          drawGlowDot(ctx, rx + u * trackW, midY, 2.0, comp.accent, 0.85);
        }
      } else if (i === rogue) {
        // Spinning crimson stall bar that hits ABORT / CRASH
        const fill = Math.min(1, state.attackAge / 1.1);
        const flash = 0.7 + 0.3 * Math.sin(t * 10);
        ctx.fillStyle = `rgba(235, 76, 68, ${0.55 * flash})`;
        ctx.fillRect(rx, y + 3, trackW * fill, laneH - 6);
        ctx.fillStyle = '#ffe5e3';
        ctx.font = '700 8.5px ui-monospace, monospace';
        ctx.fillText(fill >= 0.98 ? comp.stallBadge : `STALLING ${Math.round(fill * 500)}ms…`, rx + 6, midY + 3);
      } else {
        // Sibling tenants queued / frozen behind the stall
        ctx.fillStyle = 'rgba(245, 124, 117, 0.55)';
        ctx.fillRect(rx + 4, midY - 2, 12, 4);
        ctx.fillStyle = 'rgba(245, 124, 117, 0.65)';
        ctx.font = '600 8px ui-monospace, monospace';
        ctx.fillText('waiting…', rx + 22, midY + 3);
      }
    }
  });

  btns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.attack = btn.dataset.concAction;
      state.attackAge = 0;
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
// Exhibit 03: Zero Ambient I/O (CBOR Message Gate vs Competitor Surface)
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
      <canvas class="zine-stage__canvas" aria-label="Message-only CBOR sandbox perimeter vs competitor host surface"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name">tinyscript</span>
        <strong class="zine-stage__m-val" data-sb-ts>[0, 7, "queue.read"] → [2, 7, rows]</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-sb-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-sb-comp>12 WASI imports + preopen FS</strong>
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
      tsValEl.textContent = '[0, 7, "queue.read"] → [2, 7, rows]';
    }
  };

  const loop = runVisibleLoop(el, (t) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 260);
    const comp = STORE.current();

    // Auto-alternate gently every 3.6s until user clicks
    const activeMode = state.manual ? state.mode : (Math.floor(t / 3.6) % 2 === 0 ? 'request' : 'attack');
    const localT = state.manual ? ((t - state.pulseStart) % 2.4) / 2.4 : (t % 3.6) / 3.6;

    const splitX = W * 0.56;
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.14)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(splitX, 12);
    ctx.lineTo(splitX, H - 12);
    ctx.stroke();

    // --- LEFT: tinyscript armored perimeter + single CBOR gate ---
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('TINYSCRIPT · 0 SYSCALLS · 0 WASI', 16, 22);

    const boxX = 20;
    const boxY = 44;
    const boxW = splitX * 0.44;
    const boxH = H - 72;

    // Guest box with solid pine border
    ctx.fillStyle = 'rgba(25, 77, 61, 0.22)';
    ctx.strokeStyle = '#3ca379';
    ctx.lineWidth = 2;
    ctx.beginPath();
    ctx.roundRect(boxX, boxY, boxW, boxH, 6);
    ctx.fill();
    ctx.stroke();

    ctx.fillStyle = '#faf6ee';
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText('GUEST SESSION', boxX + boxW * 0.5, boxY + 24);
    ctx.fillStyle = '#79d4b2';
    ctx.font = '600 9px ui-monospace, monospace';
    ctx.fillText(activeMode === 'request' && localT > 0.25 && localT < 0.78 ? 'STATUS: PARKED' : 'PURE MEMORY', boxX + boxW * 0.5, boxY + 40);

    // Host Policy Gate on right of left half
    const hostX = splitX - 88;
    const hostY = boxY + 24;
    const hostW = 72;
    const hostH = boxH - 48;
    ctx.fillStyle = 'rgba(240, 219, 79, 0.1)';
    ctx.strokeStyle = 'rgba(240, 219, 79, 0.55)';
    ctx.lineWidth = 1.4;
    ctx.beginPath();
    ctx.roundRect(hostX, hostY, hostW, hostH, 5);
    ctx.fill();
    ctx.stroke();
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 9px ui-monospace, monospace';
    ctx.fillText('HOST', hostX + hostW * 0.5, hostY + 22);
    ctx.fillText('POLICY', hostX + hostW * 0.5, hostY + 34);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 8px ui-monospace, monospace';
    ctx.fillText('CBOR v2', hostX + hostW * 0.5, hostY + hostH - 12);

    const gateY = boxY + boxH * 0.52;
    const wallX = boxX + boxW;

    // Draw narrow CBOR pipe
    ctx.strokeStyle = 'rgba(240, 219, 79, 0.35)';
    ctx.lineWidth = 1.5;
    ctx.setLineDash([4, 4]);
    ctx.beginPath();
    ctx.moveTo(wallX, gateY);
    ctx.lineTo(hostX, gateY);
    ctx.stroke();
    ctx.setLineDash([]);

    if (activeMode === 'request') {
      // Phase 1: [0, 7, "queue.read"] travels Guest -> Host; Phase 2: [2, 7, rows] returns
      const outbound = localT < 0.5;
      const u = outbound ? localT * 2 : (localT - 0.5) * 2;
      const px = outbound
        ? (boxX + boxW * 0.5) + u * (hostX + 12 - (boxX + boxW * 0.5))
        : (hostX + 12) - u * (hostX + 12 - (boxX + boxW * 0.5));
      const py = outbound ? gateY - 10 : gateY + 12;
      const color = outbound ? '#f0db4f' : '#4ad695';
      drawGlowDot(ctx, px, py, 3.6, color, 1);

      ctx.fillStyle = color;
      ctx.font = '700 8.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(outbound ? '[0, 7, "queue.read"]' : '[2, 7, rows] ✓', (wallX + hostX) * 0.5, outbound ? gateY - 24 : gateY + 30);
    } else {
      // Attack: fs.readFile slams into the solid perimeter wall & shatters into sparks!
      const hitAt = 0.38;
      const atkY = boxY + boxH * 0.72;
      if (localT < hitAt) {
        const u = localT / hitAt;
        const px = boxX + 20 + u * (wallX - boxX - 24);
        drawGlowDot(ctx, px, atkY, 3.8, '#f06a62', 1);
      } else {
        const bang = Math.min(1, (localT - hitAt) / 0.45);
        // Perimeter flash
        ctx.strokeStyle = `rgba(240, 106, 98, ${1 - bang})`;
        ctx.lineWidth = 3;
        ctx.beginPath();
        ctx.moveTo(wallX, atkY - 22);
        ctx.lineTo(wallX, atkY + 22);
        ctx.stroke();

        // Shatter sparks
        for (let s = 0; s < 8; s++) {
          const ang = Math.PI * 0.65 + (s / 7) * Math.PI * 0.7;
          const dist = bang * 30;
          const sx = wallX + Math.cos(ang) * dist;
          const sy = atkY + Math.sin(ang) * dist;
          drawGlowDot(ctx, sx, sy, 2 * (1 - bang * 0.6), '#f06a62', 1 - bang);
        }
        ctx.fillStyle = '#f57c75';
        ctx.font = '700 9px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText('BLOCKED · NO FS', boxX + boxW * 0.5, atkY - 12);
      }
    }

    // --- RIGHT: Selected Competitor Surface ---
    const rx = splitX + 16;
    const rw = W - rx - 16;
    ctx.fillStyle = '#faf6ee';
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(`${comp.name.toUpperCase()} · HOST SURFACE`, rx, 22);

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
      ctx.font = '600 9.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(port, px + cellW * 0.5, py + 20);
    });

    ctx.fillStyle = activeMode === 'attack' ? '#f57c75' : '#a89986';
    ctx.font = '600 9px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(comp.surfaceWarning, rx, H - 22, rw);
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
// Exhibit 04: Compile Once (Bytecode & Standalone WASM) + TypeScript Hints
// ---------------------------------------------------------------------------
function mountCompilerExhibit(el) {
  const state = {
    typed: true,
    target: 'wasm', // 'wasm' | 'c11'
    hintProg: 1,
  };

  el.innerHTML = `
    <div class="zine-stage__bar">
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-cmp-typed="true" aria-pressed="true">TypeScript hints</button>
        <button type="button" class="zine-stage__btn" data-cmp-typed="false" aria-pressed="false">Plain JS</button>
      </div>
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-cmp-target="wasm" aria-pressed="true">Standalone WASM</button>
        <button type="button" class="zine-stage__btn" data-cmp-target="c11" aria-pressed="false">C11 Bytecode</button>
      </div>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Animated compiler prism showing TypeScript unboxing and dual C11 / standalone WASM output"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name" data-cmp-ts-name>tinyscript · TS hints → WASM</span>
        <strong class="zine-stage__m-val" data-cmp-ts>−46.4% Ir · 576 KB core / 1.05 MB full</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-cmp-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-cmp-comp>Double-interpreted in WASI</strong>
      </div>
    </div>
  `;

  const typedBtns = [...el.querySelectorAll('[data-cmp-typed]')];
  const targetBtns = [...el.querySelectorAll('[data-cmp-target]')];
  const tsNameEl = el.querySelector('[data-cmp-ts-name]');
  const tsValEl = el.querySelector('[data-cmp-ts]');
  const compNameEl = el.querySelector('[data-cmp-comp-name]');
  const compValEl = el.querySelector('[data-cmp-comp]');
  const canvas = el.querySelector('canvas');

  const syncMetrics = () => {
    const comp = STORE.current();
    compNameEl.textContent = comp.name;
    compValEl.textContent = comp.pipelineSpeedNote;
    const modeLabel = state.typed ? 'TS hints' : 'Plain JS';
    const tgtLabel = state.target === 'wasm' ? 'Standalone WASM' : 'Zero-JIT C11';
    tsNameEl.textContent = `tinyscript · ${modeLabel} → ${tgtLabel}`;
    if (state.typed && state.target === 'wasm') {
      tsValEl.textContent = '−46.4% Ir · 576 KB gz core · 99.0% Node parity';
    } else if (state.typed && state.target === 'c11') {
      tsValEl.textContent = 'shipping.ts −46.4% Ir · orders.ts −19.2% Ir';
    } else if (!state.typed && state.target === 'wasm') {
      tsValEl.textContent = '11/11 npm libs match V8 · 0 WASI imports';
    } else {
      tsValEl.textContent = '18/18 microbenches beat QuickJS-ng (1.6–7.3×)';
    }
  };

  const loop = runVisibleLoop(el, (t, dt) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 260);
    const comp = STORE.current();
    const wantHint = state.typed ? 1 : 0;
    state.hintProg += (wantHint - state.hintProg) * Math.min(1, dt * 6);

    const topAreaH = H * 0.64;
    const prismX = W * 0.40;
    const prismY = topAreaH * 0.54;
    const boxW = Math.min(162, Math.max(122, W * 0.30));
    const boxLeft = W - boxW - 14;
    const boxCenterX = boxLeft + boxW * 0.5;

    // Header
    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('TINYSCRIPT · ONE TYPED IR · TWO TARGETS', 16, 20);

    // Input node (JS / TS source)
    ctx.fillStyle = 'rgba(241, 230, 210, 0.08)';
    ctx.strokeStyle = state.typed ? '#f0db4f' : '#a89986';
    ctx.lineWidth = 1.4;
    ctx.beginPath();
    ctx.roundRect(16, prismY - 26, 78, 52, 5);
    ctx.fill();
    ctx.stroke();
    ctx.fillStyle = state.typed ? '#f0db4f' : '#faf6ee';
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText(state.typed ? 'app.ts' : 'app.js', 55, prismY - 3);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(state.typed ? 'unboxed hints' : 'dynamic JS', 55, prismY + 13);

    // Stream into prism
    ctx.strokeStyle = 'rgba(240, 219, 79, 0.25)';
    ctx.lineWidth = 2;
    ctx.beginPath();
    ctx.moveTo(94, prismY);
    ctx.lineTo(prismX - 38, prismY);
    ctx.stroke();

    for (let k = 0; k < 4; k++) {
      const u = (t * (0.65 + state.hintProg * 0.45) + k * 0.25) % 1;
      const px = 96 + u * (prismX - 134);
      drawGlowDot(ctx, px, prismY, 2.3, state.typed ? '#f0db4f' : '#cbbba2', 0.95);
    }

    // Glowing geometric TYPED IR prism
    ctx.save();
    const grad = ctx.createLinearGradient(prismX - 38, prismY - 36, prismX + 38, prismY + 36);
    grad.addColorStop(0, 'rgba(25, 77, 61, 0.85)');
    grad.addColorStop(1, 'rgba(240, 219, 79, 0.28)');
    ctx.fillStyle = grad;
    ctx.strokeStyle = '#f0db4f';
    ctx.lineWidth = 1.8;
    ctx.beginPath();
    ctx.moveTo(prismX, prismY - 38);
    ctx.lineTo(prismX + 42, prismY);
    ctx.lineTo(prismX, prismY + 38);
    ctx.lineTo(prismX - 42, prismY);
    ctx.closePath();
    ctx.fill();
    ctx.stroke();
    ctx.fillStyle = '#faf6ee';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.fillText('TYPED', prismX, prismY - 3);
    ctx.fillStyle = '#f0db4f';
    ctx.fillText('IR', prismX, prismY + 11);
    ctx.restore();

    // NaN-box Guard shield badge when TypeScript hints active
    if (state.hintProg > 0.15) {
      ctx.save();
      ctx.globalAlpha = state.hintProg;
      ctx.fillStyle = 'rgba(74, 214, 149, 0.16)';
      ctx.strokeStyle = '#4ad695';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.roundRect(prismX - 46, prismY + 42, 92, 17, 9);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = '#79d4b2';
      ctx.font = '700 8px ui-monospace, monospace';
      ctx.fillText('NaN-BOX GUARD ✓', prismX, prismY + 53.5);
      ctx.restore();
    }

    // Dual output branches: Top = Standalone .wasm, Bottom = C11 .tsb
    const wasmY = prismY - 28;
    const c11Y = prismY + 28;
    const drawBranch = (y, active, title, sub) => {
      ctx.strokeStyle = active ? 'rgba(240, 219, 79, 0.55)' : 'rgba(241, 230, 210, 0.14)';
      ctx.lineWidth = active ? 2.4 : 1.2;
      ctx.beginPath();
      ctx.moveTo(prismX + 40, prismY);
      ctx.quadraticCurveTo(prismX + 74, y, boxLeft - 2, y);
      ctx.stroke();

      // Velocity packets along active branch
      const count = active ? (state.typed ? 5 : 3) : 1;
      const speed = active ? (state.typed ? 1.15 : 0.68) : 0.35;
      for (let i = 0; i < count; i++) {
        const u = (t * speed + i / count) % 1;
        const [px, py] = quadBezier([prismX + 40, prismY], [prismX + 74, y], [boxLeft - 2, y], u);
        drawGlowDot(ctx, px, py, active ? (state.typed ? 2.8 : 3.4) : 1.8, active ? '#f0db4f' : '#84796c', active ? 1 : 0.45);
      }

      // Destination chip
      ctx.fillStyle = active ? 'rgba(240, 219, 79, 0.14)' : 'rgba(241, 230, 210, 0.04)';
      ctx.strokeStyle = active ? '#f0db4f' : 'rgba(241, 230, 210, 0.18)';
      ctx.lineWidth = active ? 1.6 : 1;
      ctx.beginPath();
      ctx.roundRect(boxLeft, y - 20, boxW, 40, 5);
      ctx.fill();
      ctx.stroke();

      ctx.fillStyle = active ? '#f0db4f' : '#a89986';
      ctx.font = '700 9.5px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(title, boxCenterX, y - 3, boxW - 14);
      ctx.fillStyle = active ? '#faf6ee' : '#7b7064';
      ctx.font = '600 8.2px ui-monospace, monospace';
      ctx.fillText(sub, boxCenterX, y + 11, boxW - 14);
    };

    drawBranch(wasmY, state.target === 'wasm', 'app.wasm (AOT)', '576 KB · Node / Wasmtime');
    drawBranch(c11Y, state.target === 'c11', 'app.tsb (C11 VM)', 'Zero-JIT · iOS & ~1 KB');

    // Bottom contrast strip: Selected Competitor pipeline
    const stripY = H - 62;
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.12)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(16, stripY - 8);
    ctx.lineTo(W - 16, stripY - 8);
    ctx.stroke();

    ctx.fillStyle = '#a89986';
    ctx.font = '700 9px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(`${comp.name.toUpperCase()} PIPELINE`, 16, stripY + 6);
    ctx.fillStyle = '#dfd3c0';
    ctx.font = '600 9px ui-monospace, monospace';
    ctx.fillText(comp.pipelineLabel, 16, stripY + 21);

    // Relative throughput bar race inside competitor strip
    const barX = 16;
    const barW = W - 32;
    const barY = stripY + 30;
    ctx.fillStyle = 'rgba(241, 230, 210, 0.08)';
    ctx.fillRect(barX, barY, barW, 8);
    const compDot = ((t * 0.45 * comp.pipelineFactor) % 1) * barW;
    ctx.fillStyle = comp.accent;
    ctx.fillRect(barX, barY, barW * comp.pipelineFactor, 8);
    drawGlowDot(ctx, barX + compDot, barY + 4, 2.2, comp.accent, 0.9);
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

  targetBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      state.target = btn.dataset.cmpTarget;
      targetBtns.forEach((b) => {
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
  // Cursor spotlight on exhibit cards
  document.querySelectorAll('[data-spotlight]').forEach((el) => {
    el.addEventListener('pointermove', (e) => {
      const r = el.getBoundingClientRect();
      el.style.setProperty('--mx', `${e.clientX - r.left}px`);
      el.style.setProperty('--my', `${e.clientY - r.top}px`);
    }, { passive: true });
  });

  // Scroll-triggered reveals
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

  // Sticky rail progress bar inside Chapter 1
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
