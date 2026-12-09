// Interactive choreography for /preview/home/:
// 1. Original WebGL micro-sandbox lattice shader over the Signal Yellow hero grid (IO-paused)
// 2. Global competitor store (quickjs-wasi default, djs, V8 isolates, QuickJS-ng)
// 3. Four 2x HiDPI truthful interactive exhibits (Memory/Offload, Scheduler+Event Loop, Sandbox, Compiler)
// 4. Scroll reveals, sticky-rail progress fill, and cursor-tracked card spotlights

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
    pipelineTitle: 'JS → QuickJS bytecode → WASI VM',
    pipelineNote: 'Double-interpreted in WASI · no AOT target',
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
    pipelineTitle: 'JS → Rust WASM VM',
    pipelineNote: 'WASM-only · no native C11 embedding',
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
    pipelineTitle: 'JS → 4-tier JIT (TurboFan)',
    pipelineNote: 'Peak JIT speed · blocked on no-JIT hosts',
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
    pipelineTitle: 'JS → QuickJS C bytecode',
    pipelineNote: 'Native C only · no standalone WASM AOT',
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
// 1. Original Hero WebGL Shader: Amber-Encased Waking Presence Ants
//    Dormant Tinyscript ants rest inside translucent amber grid cells like
//    parked sessions, intermittently waking in spasmic wiggling/dancing bursts
//    (or when woken by the cursor) before parking back into stillness.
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
    uniform float u_dpr;

    float hash21(vec2 p) {
      p = fract(p * vec2(127.1, 311.7));
      p += dot(p, p + 34.23);
      return fract(p.x * p.y);
    }

    mat2 rot2(float a) {
      float c = cos(a);
      float s = sin(a);
      return mat2(c, -s, s, c);
    }

    float sdSegment(vec2 p, vec2 a, vec2 b) {
      vec2 pa = p - a;
      vec2 ba = b - a;
      float h = clamp(dot(pa, ba) / max(dot(ba, ba), 0.0001), 0.0, 1.0);
      return length(pa - ba * h);
    }

    float sdEllipseApprox(vec2 p, vec2 r) {
      return (length(p / r) - 1.0) * min(r.x, r.y);
    }

    float smin(float a, float b, float k) {
      float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
      return mix(b, a, h) - k * h * (1.0 - h);
    }

    // Articulated Tinyscript ant SDF in local cell space [-0.5, 0.5]
    // Returns vec2(bodyAndLegsDist, antennaDist)
    vec2 sdAnt(vec2 p, float t, float seed, float awake) {
      // Spasmic wiggling/dancing body jitter + scuttle when awake
      float sp1 = sin(t * 29.0 + seed * 83.0);
      float sp2 = sin(t * 47.0 + seed * 41.0);
      float sp3 = cos(t * 21.0 + seed * 67.0);
      float wiggle = awake * (sp1 * 0.34 + sp2 * 0.18);
      vec2 scuttle = awake * vec2(sp3 * 0.052, sp1 * 0.042);

      // Resting angle unique to each amber cell + live spasmic twist
      float angle = (seed - 0.5) * 6.2831 + wiggle;
      vec2 q = rot2(angle) * (p - scuttle);

      // Slight abdomen wag when dancing
      float tailWag = awake * sin(t * 38.0 + seed * 29.0) * 0.24;
      vec2 qTail = rot2(tailWag) * (q - vec2(0.0, -0.04)) + vec2(0.0, -0.04);

      // 3-segment ant body: head (+y), thorax (center), gaster/abdomen (-y)
      float dHead = sdEllipseApprox(q - vec2(0.0, 0.145), vec2(0.056, 0.064));
      float dThorax = sdEllipseApprox(q - vec2(0.0, 0.015), vec2(0.040, 0.068));
      float dGaster = sdEllipseApprox(qTail - vec2(0.0, -0.155), vec2(0.068, 0.095));
      float dBody = smin(smin(dHead, dThorax, 0.018), dGaster, 0.022);

      // Mirror x for 3 pairs of articulated legs, keeping left/right out of phase
      float side = q.x < 0.0 ? -1.0 : 1.0;
      vec2 m = vec2(abs(q.x), q.y);
      float phaseOff = side * 1.9 + seed * 37.0;

      // Front leg pair (reaches forward & out)
      float tw1 = awake * (sin(t * 33.0 + phaseOff) * 0.09 + sin(t * 57.0 + phaseOff) * 0.04);
      vec2 fHip = vec2(0.028, 0.055);
      vec2 fKnee = vec2(0.125, 0.125 + tw1 * 0.7);
      vec2 fFoot = vec2(0.195 + tw1 * 0.55, 0.215 + tw1);
      float dL1 = min(sdSegment(m, fHip, fKnee), sdSegment(m, fKnee, fFoot)) - 0.0125;

      // Middle leg pair (splayed sideways)
      float tw2 = awake * (sin(t * 39.0 + phaseOff + 2.1) * 0.095 + cos(t * 63.0 + phaseOff) * 0.04);
      vec2 mHip = vec2(0.030, 0.010);
      vec2 mKnee = vec2(0.140, 0.018 + tw2 * 0.6);
      vec2 mFoot = vec2(0.235 + tw2 * 0.4, -0.025 + tw2);
      float dL2 = min(sdSegment(m, mHip, mKnee), sdSegment(m, mKnee, mFoot)) - 0.0125;

      // Rear leg pair (sweeps back past abdomen)
      float tw3 = awake * (sin(t * 31.0 + phaseOff + 4.2) * 0.10 + sin(t * 51.0 + phaseOff) * 0.04);
      vec2 rHip = vec2(0.028, -0.035);
      vec2 rKnee = vec2(0.130, -0.105 + tw3 * 0.6);
      vec2 rFoot = vec2(0.185 + tw3 * 0.45, -0.235 + tw3);
      float dL3 = min(sdSegment(m, rHip, rKnee), sdSegment(m, rKnee, rFoot)) - 0.0125;

      float dLegs = min(dL1, min(dL2, dL3));

      // Bent antennae (flicking spasmically when awake, pine-tinted like logo-mark)
      float atw = awake * (sin(t * 43.0 + phaseOff + 0.8) * 0.075 + cos(t * 67.0 + seed * 19.0) * 0.03);
      vec2 aRoot = vec2(0.026, 0.195);
      vec2 aBend = vec2(0.078 + atw * 0.4, 0.260 + atw * 0.5);
      vec2 aTip  = vec2(0.145 + atw * 0.7, 0.285 - atw * 0.6);
      float dAnt = min(sdSegment(m, aRoot, aBend), sdSegment(m, aBend, aTip)) - 0.011;

      return vec2(min(dBody, dLegs), dAnt);
    }

    void main() {
      vec2 uv = gl_FragCoord.xy / u_res;
      float aspect = u_res.x / max(u_res.y, 1.0);

      // Align amber tiles cleanly to 2x2 (80 CSS px) blocks of the hero 40px drafting grid
      float cellPx = 80.0 * max(1.0, u_dpr);
      vec2 gridCoord = gl_FragCoord.xy / cellPx;
      vec2 cellID = floor(gridCoord);
      vec2 cellUV = fract(gridCoord);
      vec2 localP = cellUV - 0.5;

      float seed = hash21(cellID);
      float seed2 = hash21(cellID + vec2(17.3, 43.1));

      // ~44% of amber squares hold an ant (keeps hero breathable and editorial)
      float hasAnt = step(0.56, seed);

      // Wake/park cycle: dormant in amber most of the time, waking in 1.7s spasmic bursts
      float period = 7.5 + seed2 * 6.5;
      float phase = mod(u_time + seed * 29.0, period);
      float burst = smoothstep(0.0, 0.18, phase) * (1.0 - smoothstep(1.35, 1.85, phase));

      // Moving the cursor near any cell also wakes its encased ant
      vec2 cellCenterUV = (cellID + 0.5) * cellPx / u_res;
      vec2 mDelta = (cellCenterUV - u_mouse) * vec2(aspect, 1.0);
      float mDist = length(mDelta);
      float mWake = smoothstep(0.24, 0.04, mDist);

      float awake = clamp(max(burst, mWake), 0.0, 1.0);

      // Subtle translucent amber resin facet per occupied square
      vec2 edgeD = abs(localP);
      float tilePad = smoothstep(0.47, 0.41, max(edgeD.x, edgeD.y));
      float tileRim = smoothstep(0.41, 0.455, max(edgeD.x, edgeD.y)) * smoothstep(0.485, 0.46, max(edgeD.x, edgeD.y));
      float resinSheen = smoothstep(0.32, -0.35, localP.x + localP.y) * tilePad;

      // Orthogonal message pulse waking cells along the grid
      float rowHash = hash21(vec2(cellID.y, 11.3));
      float bus = step(0.66, rowHash) * exp(-abs(fract((gridCoord.x - u_time * (0.9 + rowHash * 1.1)) * 0.11 + rowHash) - 0.5) * 24.0);

      // Compute crisp AA ant silhouette inside occupied cells
      float aa = 1.6 / cellPx;
      float bodyMask = 0.0;
      float antMask = 0.0;
      if (hasAnt > 0.5) {
        vec2 d = sdAnt(localP, u_time, seed, awake);
        bodyMask = 1.0 - smoothstep(-aa, aa, d.x);
        antMask = (1.0 - smoothstep(-aa, aa, d.y)) * (1.0 - bodyMask * 0.7);
      }

      // Brand palette: umber body (#302A26), pine antennae/wake glow (#194d3d), warm amber facet
      vec3 cUmber = vec3(0.188, 0.165, 0.149);
      vec3 cPine  = vec3(0.098, 0.302, 0.239);
      vec3 cAmber = vec3(0.760, 0.545, 0.060);
      vec3 cGloss = vec3(1.000, 0.980, 0.800);

      // Compose amber resin tile + encased ant
      vec3 col = mix(cAmber, cPine, awake * 0.55);
      float tileAlpha = hasAnt * (
        tilePad * (0.045 + awake * 0.085) +
        tileRim * (0.08 + awake * 0.22)
      ) + bus * tilePad * 0.065;

      // Warm diagonal glass reflection over occupied amber cells
      col = mix(col, cGloss, resinSheen * hasAnt * (0.36 - awake * 0.16));

      // Layer the ant silhouette on top: faint amber-encased fossil when dormant, sharp & vibrant when awake!
      float antOpacity = mix(0.155, 0.44, awake);
      float figureMask = max(bodyMask, antMask);
      vec3 figureCol = mix(cUmber, cPine, antMask * (0.45 + awake * 0.55));
      // Subtle warm amber tint over dormant ants so they read as encased inside resin
      figureCol = mix(figureCol, cAmber * 0.58, (1.0 - awake) * 0.35);

      float finalAlpha = max(tileAlpha, figureMask * antOpacity);
      vec3 finalCol = mix(col, figureCol, clamp(figureMask * 1.15, 0.0, 1.0));

      // Keep far-left headline contrast super sharp while letting ants shine across the hero
      float headlineGuard = mix(0.55, 1.0, smoothstep(0.04, 0.48, uv.x));
      float edgeFade = smoothstep(0.0, 0.08, uv.y) * smoothstep(1.0, 0.90, uv.y);

      gl_FragColor = vec4(finalCol, finalAlpha * headlineGuard * edgeFade);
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
  const uPixelRatio = gl.getUniformLocation(prog, 'u_dpr');

  let mx = 0.68;
  let my = 0.56;
  let dpr = Math.min(devicePixelRatio || 1, 2);
  let visible = true;
  let raf = 0;

  const resize = () => {
    dpr = Math.min(devicePixelRatio || 1, 2);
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
    gl.uniform1f(uTime, REDUCED ? 2.4 : now * 0.001);
    gl.uniform2f(uMouse, mx, my);
    gl.uniform1f(uPixelRatio, dpr);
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
// Exhibit 01: Memory Density & Offload from RAM (animates BOTH sides offloading!)
// ---------------------------------------------------------------------------
function mountMemoryExhibit(el) {
  const counts = [100, 1000, 10000, 50000, 100000];
  const state = {
    idx: 2, // 10,000 default
    offloaded: false,
    offloadProg: 0,
    tsHeight: 14,
    compHeight: 90,
  };

  el.innerHTML = `
    <div class="zine-stage__bar">
      <label class="zine-stage__slider-wrap">
        <span class="zine-stage__label">Idle sessions</span>
        <input class="zine-stage__slider" type="range" min="0" max="4" step="1" value="2" aria-label="Idle sessions count">
        <strong class="zine-stage__count" data-mem-count>10,000</strong>
      </label>
      <button type="button" class="zine-stage__btn" data-mem-offload aria-pressed="false">Offload from RAM</button>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="RAM and storage offload comparison between tinyscript and selected competitor"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name">tinyscript</span>
        <strong class="zine-stage__m-val" data-mem-ts>11 MB RAM</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-mem-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-mem-comp>12.8 GB RAM</strong>
      </div>
    </div>
  `;

  const slider = el.querySelector('.zine-stage__slider');
  const countEl = el.querySelector('[data-mem-count]');
  const offloadBtn = el.querySelector('[data-mem-offload]');
  const tsValEl = el.querySelector('[data-mem-ts]');
  const compNameEl = el.querySelector('[data-mem-comp-name]');
  const compValEl = el.querySelector('[data-mem-comp]');
  const canvas = el.querySelector('canvas');

  const syncMetrics = () => {
    const n = counts[state.idx];
    const comp = STORE.current();
    const tsLiveKiB = 37 + n * 1.1;
    const compLiveKiB = n * comp.kibPerSession;
    const compOffRawKiB = n * comp.offloadRawKiB;
    const compOffGzKiB = n * comp.offloadGzKiB;
    const oom = (!state.offloaded || !comp.canOffload) && compLiveKiB > 16 * 1024 * 1024;

    countEl.textContent = n.toLocaleString('en-US');
    compNameEl.textContent = comp.name;

    if (state.offloaded) {
      tsValEl.textContent = '0 B RAM · data only (+0 B VM overhead)';
      if (comp.canOffload) {
        compValEl.textContent = `0 B RAM · +${fmtBytes(compOffGzKiB)} gz (+${fmtBytes(compOffRawKiB)} raw VM)`;
        compValEl.classList.toggle('is-danger', compOffRawKiB > 4 * 1024 * 1024);
      } else {
        compValEl.textContent = `${fmtBytes(compLiveKiB)} stuck in RAM${oom ? ' · OOM!' : ''}`;
        compValEl.classList.toggle('is-danger', true);
      }
    } else {
      tsValEl.textContent = `${fmtBytes(tsLiveKiB)} RAM (~1 KB / session)`;
      compValEl.textContent = `${fmtBytes(compLiveKiB)} RAM${oom ? ' · OOM!' : ''}`;
      compValEl.classList.toggle('is-danger', oom);
    }
  };

  const loop = runVisibleLoop(el, (t, dt) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 266);
    const n = counts[state.idx];
    const comp = STORE.current();

    const targetOff = state.offloaded ? 1 : 0;
    state.offloadProg += (targetOff - state.offloadProg) * Math.min(1, dt * 6.0);
    const off = state.offloadProg;

    const ramCeilingKiB = 16 * 1024 * 1024; // 16 GB server RAM ceiling
    const tsRAM = 37 + n * 1.1 * (1 - off);
    const compRAM = comp.canOffload
      ? n * comp.kibPerSession * (1 - off)
      : n * comp.kibPerSession;

    const ceilingY = H * 0.30;
    const floorY = H * 0.78;
    const availH = floorY - ceilingY;
    const toH = (kib) => {
      if (kib <= 64) return 8;
      const ratio = kib / ramCeilingKiB;
      if (ratio <= 1) return 10 + Math.pow(ratio, 0.42) * availH;
      return availH + Math.min(H * 0.21, Math.log10(ratio) * 32 + 12);
    };

    state.tsHeight += (toH(tsRAM) - state.tsHeight) * Math.min(1, dt * 11);
    state.compHeight += (toH(compRAM) - state.compHeight) * Math.min(1, dt * 11);

    // Subtle vertical divider between tinyscript half and competitor half
    const midX = W * 0.5;
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.12)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(midX, 14);
    ctx.lineTo(midX, H - 14);
    ctx.stroke();

    // 16 GB Server RAM ceiling line
    const oom = compRAM > ramCeilingKiB;
    ctx.save();
    ctx.setLineDash([5, 5]);
    ctx.strokeStyle = oom ? 'rgba(235, 92, 85, 0.75)' : 'rgba(241, 230, 210, 0.22)';
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    ctx.moveTo(14, ceilingY);
    ctx.lineTo(W - 14, ceilingY);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = oom ? '#f57c75' : '#a89986';
    ctx.font = '700 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('16 GB RAM CEILING', 16, ceilingY - 6);
    ctx.restore();

    // --- LEFT HALF: tinyscript RAM + plain-data storage ---
    const tsX = W * 0.15;
    const tsStoreX = W * 0.37;
    const storeY = floorY - 6;

    drawIsoBox(ctx, tsX, floorY, 32, 16, Math.max(8, state.tsHeight), '#f0db4f', '#257d5c', '#194d3d', 1);

    const pulse = off > 0.08 ? 0.5 + 0.5 * Math.sin(t * 5) : 0;
    drawStorageStack(
      ctx, tsStoreX, storeY,
      off > 0.2 ? 2 : 1,
      'STORAGE',
      off > 0.25 ? 'data only' : '0 B',
      '#79d4b2', '#257d5c', '#194d3d',
      off > 0.2, pulse,
    );
    if (off > 0.55) {
      ctx.fillStyle = '#79d4b2';
      ctx.font = '600 8px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText('+0 B VM overhead', tsStoreX, storeY + 37);
    }

    if (off > 0.05) {
      const p0 = [tsX + 20, floorY - Math.max(10, state.tsHeight * 0.5)];
      const p1 = [(tsX + tsStoreX) * 0.5, floorY - 56];
      const p2 = [tsStoreX - 16, storeY - 8];
      ctx.strokeStyle = `rgba(240, 219, 79, ${0.35 * off})`;
      ctx.lineWidth = 1.3;
      ctx.beginPath();
      ctx.moveTo(p0[0], p0[1]);
      ctx.quadraticCurveTo(p1[0], p1[1], p2[0], p2[1]);
      ctx.stroke();
      for (let k = 0; k < 4; k++) {
        const u = (t * 0.9 + k * 0.25) % 1;
        const [px, py] = quadBezier(p0, p1, p2, u);
        drawGlowDot(ctx, px, py, 2.0, '#f0db4f', off);
      }
    }

    ctx.fillStyle = '#f0db4f';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText('TINYSCRIPT', tsX, floorY + 28);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(off > 0.5 ? '0 B idle RAM' : '~1 KB / session', tsX, floorY + 40);

    // --- RIGHT HALF: Competitor RAM + massive VM snapshot storage ---
    const compX = W * 0.65;
    const compStoreX = W * 0.87;
    const compTopC = oom ? '#f06a62' : comp.accent;
    const compLeftC = oom ? '#b53a35' : '#6c5a49';
    const compRightC = oom ? '#7d2320' : '#4a3d32';

    drawIsoBox(ctx, compX, floorY, 34, 16, Math.max(8, state.compHeight), compTopC, compLeftC, compRightC, 1);

    if (comp.canOffload) {
      const compOffRawKiB = n * comp.offloadRawKiB;
      const compOffGzKiB = n * comp.offloadGzKiB;
      // Tall heavy snapshot stack (visually dwarfs tinyscript's 2-layer stack!)
      const stackLayers = off > 0.2 ? Math.min(8, 3 + state.idx) : 1;
      drawStorageStack(
        ctx, compStoreX, storeY,
        stackLayers,
        'VM SNAPSHOTS',
        off > 0.25 ? `${fmtBytes(compOffGzKiB)} gz` : '0 B',
        '#f2a65a', '#b55635', '#78321e',
        off > 0.2, pulse,
      );

      if (off > 0.05) {
        const p0 = [compX + 20, floorY - Math.max(12, state.compHeight * 0.5)];
        const p1 = [(compX + compStoreX) * 0.5, floorY - 70];
        const p2 = [compStoreX - 16, storeY - 22];
        ctx.strokeStyle = `rgba(242, 166, 90, ${0.42 * off})`;
        ctx.lineWidth = 2.6;
        ctx.beginPath();
        ctx.moveTo(p0[0], p0[1]);
        ctx.quadraticCurveTo(p1[0], p1[1], p2[0], p2[1]);
        ctx.stroke();

        // Heavy chunky memory blocks transferring to storage
        for (let k = 0; k < 4; k++) {
          const u = (t * 0.55 + k * 0.25) % 1;
          const [px, py] = quadBezier(p0, p1, p2, u);
          ctx.fillStyle = `rgba(242, 166, 90, ${0.9 * off})`;
          ctx.fillRect(px - 5, py - 4, 10, 8);
          ctx.strokeStyle = '#120d09';
          ctx.lineWidth = 0.8;
          ctx.strokeRect(px - 5, py - 4, 10, 8);
        }
      }
      if (off > 0.55) {
        ctx.fillStyle = '#f2a65a';
        ctx.font = '600 8px ui-monospace, monospace';
        ctx.textAlign = 'center';
        ctx.fillText(`${fmtBytes(compOffRawKiB)} raw`, compStoreX, storeY + 37);
      }
    } else {
      // Cannot portably offload live sessions
      ctx.fillStyle = off > 0.3 ? 'rgba(235, 76, 68, 0.16)' : 'rgba(241, 230, 210, 0.05)';
      ctx.strokeStyle = off > 0.3 ? 'rgba(245, 124, 117, 0.55)' : 'rgba(241, 230, 210, 0.15)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.roundRect(compStoreX - 38, storeY - 26, 76, 38, 4);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = off > 0.3 ? '#f57c75' : '#8a7d6c';
      ctx.font = '700 8px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText('NO LIVE', compStoreX, storeY - 9);
      ctx.fillText('OFFLOAD', compStoreX, storeY + 3);
    }

    // OOM badge when exceeding 16 GB ceiling
    if (oom) {
      const alarm = 0.55 + 0.45 * Math.sin(t * 7);
      const badgeY = Math.max(20, floorY - state.compHeight - 16);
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
    } else if (!state.offloaded || !comp.canOffload) {
      ctx.fillStyle = '#faf6ee';
      ctx.font = '700 9px ui-monospace, monospace';
      ctx.textAlign = 'center';
      ctx.fillText(fmtBytes(compRAM), compX, floorY - state.compHeight - 8);
    }

    ctx.fillStyle = oom ? '#f57c75' : '#faf6ee';
    ctx.font = '700 9.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText(comp.name.toUpperCase(), compX, floorY + 28);
    ctx.fillStyle = '#a89986';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(
      off > 0.5 && comp.canOffload ? '0 B RAM · build-tied' : `${fmtBytes(comp.kibPerSession)} / VM`,
      compX,
      floorY + 40,
    );
  });

  slider.addEventListener('input', () => {
    state.idx = Number(slider.value);
    syncMetrics();
    loop.kick();
  });

  offloadBtn.addEventListener('click', () => {
    state.offloaded = !state.offloaded;
    offloadBtn.setAttribute('aria-pressed', state.offloaded ? 'true' : 'false');
    offloadBtn.classList.toggle('is-active', state.offloaded);
    offloadBtn.textContent = state.offloaded ? 'Restore to RAM' : 'Offload from RAM';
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
// Exhibit 04: Crystal-Clear Compilation Pipeline (NO mystery dots, NO truncation)
// ---------------------------------------------------------------------------
function mountCompilerExhibit(el) {
  const state = {
    typed: true,
    target: 'wasm', // 'wasm' | 'c11'
    pulse: 0,
  };

  el.innerHTML = `
    <div class="zine-stage__bar">
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-cmp-typed="true" aria-pressed="true">TypeScript hints</button>
        <button type="button" class="zine-stage__btn" data-cmp-typed="false" aria-pressed="false">Plain JS</button>
      </div>
      <div class="zine-stage__btn-group">
        <button type="button" class="zine-stage__btn is-active" data-cmp-target="wasm" aria-pressed="true">Standalone WASM</button>
        <button type="button" class="zine-stage__btn" data-cmp-target="c11" aria-pressed="false">Embedded C11</button>
      </div>
    </div>
    <div class="zine-stage__canvas-wrap">
      <canvas class="zine-stage__canvas" aria-label="Clear 3-stage compiler diagram: source to unboxed IR to standalone WASM or embedded C11"></canvas>
    </div>
    <div class="zine-stage__metrics">
      <div class="zine-stage__metric zine-stage__metric--ts">
        <span class="zine-stage__m-name" data-cmp-ts-name>tinyscript · WASM</span>
        <strong class="zine-stage__m-val" data-cmp-ts>576 KB core · 1.05 MB full · 0 WASI</strong>
      </div>
      <div class="zine-stage__metric zine-stage__metric--comp">
        <span class="zine-stage__m-name" data-cmp-comp-name>quickjs-wasi</span>
        <strong class="zine-stage__m-val" data-cmp-comp>Double-interpreted in WASI · no AOT</strong>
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
    compValEl.textContent = comp.pipelineNote;

    if (state.target === 'wasm') {
      tsNameEl.textContent = state.typed ? 'tinyscript · TS → WASM' : 'tinyscript · JS → WASM';
      tsValEl.textContent = state.typed
        ? '−46% instructions · 576 KB core / 1.05 MB full'
        : '576 KB core / 1.05 MB full · 0 WASI';
    } else {
      tsNameEl.textContent = state.typed ? 'tinyscript · TS → C11' : 'tinyscript · JS → C11';
      tsValEl.textContent = state.typed
        ? 'shipping.ts: −46% instructions · zero JIT'
        : 'Zero-JIT C11 · mobile & embedded hosts';
    }
  };

  const drawArrow = (ctx, x1, y1, x2, y2, active, t) => {
    ctx.save();
    ctx.strokeStyle = active ? '#f0db4f' : 'rgba(241, 230, 210, 0.22)';
    ctx.lineWidth = active ? 2 : 1.2;
    ctx.beginPath();
    ctx.moveTo(x1, y1);
    ctx.lineTo(x2 - 5, y2);
    ctx.stroke();

    // Crisp arrowhead
    ctx.fillStyle = active ? '#f0db4f' : 'rgba(241, 230, 210, 0.28)';
    ctx.beginPath();
    ctx.moveTo(x2, y2);
    ctx.lineTo(x2 - 7, y2 - 4);
    ctx.lineTo(x2 - 7, y2 + 4);
    ctx.closePath();
    ctx.fill();

    // Subtle single pulse traveling along the active arrow
    if (active && !REDUCED) {
      const u = (t * 0.75) % 1;
      const px = x1 + u * (x2 - 7 - x1);
      const py = y1 + u * (y2 - y1);
      drawGlowDot(ctx, px, py, 2.4, '#f0db4f', 0.95);
    }
    ctx.restore();
  };

  const loop = runVisibleLoop(el, (t) => {
    const { ctx, W, H } = prepCanvas(canvas, 540, 266);
    const comp = STORE.current();

    const pad = 16;
    const midY = H * 0.44;

    // 3 clear horizontal columns: 1) Source  2) Compiler + Hints  3) Target outputs
    const col1W = Math.min(118, W * 0.22);
    const col2W = Math.min(168, W * 0.31);
    const col3W = Math.min(186, W - pad * 2 - col1W - col2W - 44);
    const col1X = pad;
    const col2X = col1X + col1W + 22;
    const col3X = col2X + col2W + 22;

    // Stage headers (1, 2, 3)
    ctx.fillStyle = '#a89986';
    ctx.font = '700 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText('1. SOURCE', col1X, 22);
    ctx.fillText('2. COMPILE ONCE', col2X, 22);
    ctx.fillText('3. SHIP TARGET', col3X, 22);

    // --- Stage 1: Source box ---
    const sH = 82;
    const sY = midY - sH * 0.5;
    ctx.fillStyle = 'rgba(241, 230, 210, 0.06)';
    ctx.strokeStyle = state.typed ? '#f0db4f' : 'rgba(241, 230, 210, 0.32)';
    ctx.lineWidth = 1.4;
    ctx.beginPath();
    ctx.roundRect(col1X, sY, col1W, sH, 5);
    ctx.fill();
    ctx.stroke();

    ctx.fillStyle = state.typed ? '#f0db4f' : '#faf6ee';
    ctx.font = '700 10.5px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText(state.typed ? 'shipping.ts' : 'shipping.js', col1X + col1W * 0.5, sY + 26, col1W - 10);
    ctx.fillStyle = '#79d4b2';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(state.typed ? 'weight: number' : 'weight (any)', col1X + col1W * 0.5, sY + 46, col1W - 10);
    ctx.fillStyle = '#a89986';
    ctx.font = '600 8px ui-monospace, monospace';
    ctx.fillText(state.typed ? 'No tsc step' : 'Strict ES2025', col1X + col1W * 0.5, sY + 64, col1W - 10);

    // Arrow 1 -> 2
    drawArrow(ctx, col1X + col1W + 2, midY, col2X - 2, midY, true, t);

    // --- Stage 2: Compiler optimization card ---
    const cH = 104;
    const cY = midY - cH * 0.5;
    ctx.fillStyle = state.typed ? 'rgba(25, 77, 61, 0.42)' : 'rgba(241, 230, 210, 0.06)';
    ctx.strokeStyle = state.typed ? '#4ad695' : 'rgba(241, 230, 210, 0.32)';
    ctx.lineWidth = 1.6;
    ctx.beginPath();
    ctx.roundRect(col2X, cY, col2W, cH, 6);
    ctx.fill();
    ctx.stroke();

    ctx.fillStyle = '#faf6ee';
    ctx.font = '700 10px ui-monospace, monospace';
    ctx.textAlign = 'center';
    ctx.fillText('tinyscript build', col2X + col2W * 0.5, cY + 23, col2W - 12);

    // Inner status pill: Unboxed vs Dynamic
    ctx.fillStyle = state.typed ? 'rgba(74, 214, 149, 0.18)' : 'rgba(241, 230, 210, 0.08)';
    ctx.strokeStyle = state.typed ? '#4ad695' : 'rgba(241, 230, 210, 0.25)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.roundRect(col2X + 10, cY + 34, col2W - 20, 24, 4);
    ctx.fill();
    ctx.stroke();

    ctx.fillStyle = state.typed ? '#79d4b2' : '#dfd3c0';
    ctx.font = '700 8.5px ui-monospace, monospace';
    ctx.fillText(state.typed ? 'Unboxed ops + guard' : 'Dynamic boxed ops', col2X + col2W * 0.5, cY + 49, col2W - 24);

    // Concrete measured benchmark readout inside Stage 2!
    ctx.fillStyle = state.typed ? '#f0db4f' : '#a89986';
    ctx.font = '700 9px ui-monospace, monospace';
    ctx.fillText(state.typed ? '1.02 ms → 0.69 ms' : '1.02 ms baseline', col2X + col2W * 0.5, cY + 76, col2W - 12);
    ctx.fillStyle = '#cbbba2';
    ctx.font = '600 8px ui-monospace, monospace';
    ctx.fillText(state.typed ? '−46% CPU instructions' : 'Safe fallback on mismatch', col2X + col2W * 0.5, cY + 91, col2W - 12);

    // --- Stage 3: Dual Target Cards (Standalone WASM top, Embedded C11 bottom) ---
    const tH = 52;
    const wasmY = midY - tH - 5;
    const c11Y = midY + 5;

    const drawTargetCard = (y, active, title, line1, line2) => {
      drawArrow(ctx, col2X + col2W + 2, midY, col3X - 2, y + tH * 0.5, active, t);

      ctx.fillStyle = active ? 'rgba(240, 219, 79, 0.14)' : 'rgba(241, 230, 210, 0.04)';
      ctx.strokeStyle = active ? '#f0db4f' : 'rgba(241, 230, 210, 0.18)';
      ctx.lineWidth = active ? 1.8 : 1;
      ctx.beginPath();
      ctx.roundRect(col3X, y, col3W, tH, 5);
      ctx.fill();
      ctx.stroke();

      ctx.fillStyle = active ? '#f0db4f' : '#9a8c7a';
      ctx.font = '700 9.5px ui-monospace, monospace';
      ctx.textAlign = 'left';
      ctx.fillText(title, col3X + 10, y + 17, col3W - 18);

      ctx.fillStyle = active ? '#faf6ee' : '#7b7064';
      ctx.font = '600 8.2px ui-monospace, monospace';
      ctx.fillText(line1, col3X + 10, y + 31, col3W - 18);
      ctx.fillStyle = active ? '#cbbba2' : '#655c52';
      ctx.fillText(line2, col3X + 10, y + 43, col3W - 18);
    };

    drawTargetCard(
      wasmY,
      state.target === 'wasm',
      'app.wasm · Standalone',
      '0 WASI · Node / Wasmtime',
      '576 KB core · 1.05 MB full',
    );
    drawTargetCard(
      c11Y,
      state.target === 'c11',
      'app.tsb · Embedded C11',
      'Zero JIT · mobile & servers',
      '~1 KB sessions in your app',
    );

    // --- Bottom contrast banner: Competitor's pipeline ---
    const footY = H - 46;
    ctx.strokeStyle = 'rgba(241, 230, 210, 0.12)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(pad, footY - 8);
    ctx.lineTo(W - pad, footY - 8);
    ctx.stroke();

    ctx.fillStyle = comp.accent;
    ctx.font = '700 8.5px ui-monospace, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(`${comp.name.toUpperCase()}:`, pad, footY + 8);
    const labelW = ctx.measureText(`${comp.name.toUpperCase()}: `).width;
    ctx.fillStyle = '#faf6ee';
    ctx.font = '600 9px ui-monospace, monospace';
    ctx.fillText(comp.pipelineTitle, pad + labelW + 4, footY + 8, W - pad * 2 - labelW - 4);

    ctx.fillStyle = '#a89986';
    ctx.font = '600 8.5px ui-monospace, monospace';
    ctx.fillText(comp.pipelineNote, pad, footY + 24, W - pad * 2);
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
