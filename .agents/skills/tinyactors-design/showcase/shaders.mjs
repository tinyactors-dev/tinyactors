// Live shader & procedural canvas specimens for the Tinyactors Design System Showcase.
// Mirrors production renderers from:
// 1. website/examples/anthill/renderer.mjs + website/demos/homepage-motion/layout.css
// 2. website/sites/tinyscript/components/compare.mjs
// 3. website/sites/tinyscript/components/home.mjs + website/.agents/skills/ant-animation/scripts/ant.mjs

const REDUCED = matchMedia('(prefers-reduced-motion: reduce)').matches;

function hexToRGB(hex) {
  const m = /^#?([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec((hex || '').trim());
  if (!m) return [0.169, 0.714, 0.451];
  return [parseInt(m[1], 16) / 255, parseInt(m[2], 16) / 255, parseInt(m[3], 16) / 255];
}

function hashCell(col, row) {
  const s = Math.sin(col * 127.1 + row * 311.7) * 43758.5453123;
  return s - Math.floor(s);
}

// ===========================================================================
// 1. Tinyactors Homepage: Field Guide Anthill Backdrop, GPU Atlas Shader & Scrim
// ===========================================================================
export function mountFieldGuideAnthill(card) {
  const stage = card.querySelector('.sb-fg-stage');
  const bgCanvas = card.querySelector('[data-fg-bg]');
  const glCanvas = card.querySelector('[data-fg-gl]');
  const badge = card.querySelector('[data-fg-badge]');
  if (!stage || !bgCanvas || !glCanvas) return () => {};

  const COLUMNS = 25;
  const ROWS = 8;
  const CELL = 96;
  const ANT_COUNT = 44;

  let width = 1;
  let height = 1;
  let dpr = 1;
  let playing = !REDUCED;
  let showHalos = true;
  let destroyed = false;
  let raf = 0;
  let simTime = 12;
  let lastNow = 0;

  // Colony nests & foraging sites on the right two-thirds (so left headline stays calm)
  const nodes = [
    { x: 0.56, y: 0.48, r: 66, kind: 'nest' },
    { x: 0.80, y: 0.28, r: 44, kind: 'food' },
    { x: 0.86, y: 0.72, r: 50, kind: 'food' },
    { x: 0.66, y: 0.80, r: 38, kind: 'food' },
    { x: 0.42, y: 0.24, r: 34, kind: 'food' },
  ];

  // Build deterministic ant trips moving along gently curved colony routes
  const ants = Array.from({ length: ANT_COUNT }, (_, i) => {
    const s1 = hashCell(i + 1, 7);
    const s2 = hashCell(i + 13, 19);
    const s3 = hashCell(i + 29, 3);
    const colony = i % 3 === 0 ? 1 : 0;
    const targetIdx = 1 + (i % (nodes.length - 1));
    const speedBand = Math.min(3, Math.floor(s2 * 4));
    const speed = [0.055, 0.085, 0.12, 0.165][speedBand];
    return {
      colony,
      targetIdx,
      speedBand,
      speed,
      offset: s1 * 10,
      arc: (s3 - 0.5) * 0.18,
      outbound: i % 2 === 0,
      size: 24 + s2 * 10,
      phase: s3 * 8,
    };
  });

  const bgCtx = bgCanvas.getContext('2d');
  let atlasImage = null;
  let glState = null;

  function initWebGL2(atlas) {
    const gl = glCanvas.getContext('webgl2', { alpha: true, premultipliedAlpha: true, antialias: false });
    if (!gl) return null;

    const vsSrc = `#version 300 es
      precision highp float;
      in vec2 a_corner;
      in vec4 a_posAngSize; // x, y, angle, size
      in vec2 a_frameRow;   // frame, row
      uniform vec2 u_res;
      out vec2 v_uv;
      flat out float v_frame;
      flat out float v_row;
      void main() {
        v_uv = a_corner;
        v_frame = a_frameRow.x;
        v_row = a_frameRow.y;
        vec2 p = a_corner - 0.5;
        float c = cos(a_posAngSize.z);
        float s = sin(a_posAngSize.z);
        vec2 rot = vec2(c * p.x - s * p.y, s * p.x + c * p.y) * a_posAngSize.w;
        vec2 px = a_posAngSize.xy + rot;
        vec2 clip = vec2(px.x / u_res.x * 2.0 - 1.0, 1.0 - px.y / u_res.y * 2.0);
        gl_Position = vec4(clip, 0.0, 1.0);
      }
    `;
    const fsSrc = `#version 300 es
      precision highp float;
      uniform sampler2D u_atlas;
      in vec2 v_uv;
      flat in float v_frame;
      flat in float v_row;
      out vec4 outColor;
      void main() {
        vec2 cell = (vec2(0.5) + v_uv * ${(CELL - 1).toFixed(1)}) / ${CELL.toFixed(1)};
        vec2 uv = (vec2(v_frame, v_row) + cell) / vec2(${COLUMNS.toFixed(1)}, ${ROWS.toFixed(1)});
        vec4 col = texture(u_atlas, uv);
        if (col.a < 0.075) discard;
        outColor = col;
      }
    `;
    const compile = (type, src) => {
      const sh = gl.createShader(type);
      gl.shaderSource(sh, src);
      gl.compileShader(sh);
      if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) return null;
      return sh;
    };
    const vs = compile(gl.VERTEX_SHADER, vsSrc);
    const fs = compile(gl.FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) return null;
    const prog = gl.createProgram();
    gl.attachShader(prog, vs);
    gl.attachShader(prog, fs);
    gl.linkProgram(prog);
    if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) return null;

    const tex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, atlas);

    const vao = gl.createVertexArray();
    gl.bindVertexArray(vao);

    const quadBuf = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, quadBuf);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);
    const locCorner = gl.getAttribLocation(prog, 'a_corner');
    gl.enableVertexAttribArray(locCorner);
    gl.vertexAttribPointer(locCorner, 2, gl.FLOAT, false, 0, 0);

    const instData = new Float32Array(ANT_COUNT * 6);
    const instBuf = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, instBuf);
    gl.bufferData(gl.ARRAY_BUFFER, instData.byteLength, gl.DYNAMIC_DRAW);

    const locPos = gl.getAttribLocation(prog, 'a_posAngSize');
    gl.enableVertexAttribArray(locPos);
    gl.vertexAttribPointer(locPos, 4, gl.FLOAT, false, 24, 0);
    gl.vertexAttribDivisor(locPos, 1);

    const locFrame = gl.getAttribLocation(prog, 'a_frameRow');
    gl.enableVertexAttribArray(locFrame);
    gl.vertexAttribPointer(locFrame, 2, gl.FLOAT, false, 24, 16);
    gl.vertexAttribDivisor(locFrame, 1);

    gl.bindVertexArray(null);
    return {
      gl,
      prog,
      vao,
      instBuf,
      instData,
      tex,
      uRes: gl.getUniformLocation(prog, 'u_res'),
      uAtlas: gl.getUniformLocation(prog, 'u_atlas'),
    };
  }

  function evalAnt(ant, t) {
    const raw = (t * ant.speed + ant.offset) % 2;
    const forward = raw < 1;
    const u = forward ? raw : 2 - raw;
    const a = nodes[0];
    const b = nodes[ant.targetIdx];
    const mx = (a.x + b.x) * 0.5 - (b.y - a.y) * ant.arc;
    const my = (a.y + b.y) * 0.5 + (b.x - a.x) * ant.arc;
    const inv = 1 - u;
    const x = (inv * inv * a.x + 2 * inv * u * mx + u * u * b.x) * width;
    const y = (inv * inv * a.y + 2 * inv * u * my + u * u * b.y) * height;
    const dx = (2 * inv * (mx - a.x) + 2 * u * (b.x - mx)) * (forward ? 1 : -1) * width;
    const dy = (2 * inv * (my - a.y) + 2 * u * (b.y - my)) * (forward ? 1 : -1) * height;
    const angle = Math.atan2(dy, dx) + Math.PI * 0.5;
    const stride = (ant.phase + t * ant.speed * 18) % 2;
    const frame = 1 + Math.floor((stride * 24) / 2) % 24;
    const row = ant.colony * 4 + ant.speedBand;
    return { x, y, angle, frame, row, size: ant.size };
  }

  function paintFieldLayer() {
    if (!bgCtx) return;
    bgCtx.setTransform(dpr, 0, 0, dpr, 0, 0);
    bgCtx.clearRect(0, 0, width, height);

    // Pheromone trail arcs connecting nest to foraging piles
    bgCtx.save();
    bgCtx.lineWidth = 1.25;
    bgCtx.setLineDash([3, 5]);
    bgCtx.strokeStyle = 'rgba(136, 110, 72, 0.24)';
    for (let i = 1; i < nodes.length; i++) {
      const a = nodes[0];
      const b = nodes[i];
      bgCtx.beginPath();
      bgCtx.moveTo(a.x * width, a.y * height);
      bgCtx.quadraticCurveTo(
        ((a.x + b.x) * 0.5) * width,
        ((a.y + b.y) * 0.5 + (i % 2 ? 0.05 : -0.05)) * height,
        b.x * width,
        b.y * height,
      );
      bgCtx.stroke();
    }
    bgCtx.restore();

    // Presence / food warm ochre radial scent halos (rgba(216,166,78,0.16) -> 0)
    if (showHalos) {
      for (const n of nodes) {
        const cx = n.x * width;
        const cy = n.y * height;
        const rad = n.kind === 'nest' ? n.r * 1.6 : n.r * 1.45;
        const grad = bgCtx.createRadialGradient(cx, cy, 0, cx, cy, rad);
        grad.addColorStop(0, n.kind === 'nest' ? 'rgba(216, 166, 78, 0.22)' : 'rgba(216, 166, 78, 0.16)');
        grad.addColorStop(1, 'rgba(216, 166, 78, 0)');
        bgCtx.fillStyle = grad;
        bgCtx.beginPath();
        bgCtx.arc(cx, cy, rad, 0, Math.PI * 2);
        bgCtx.fill();
      }
    }

    // Subtle organic mound & food granules
    for (const n of nodes) {
      const cx = n.x * width;
      const cy = n.y * height;
      if (n.kind === 'nest') {
        bgCtx.fillStyle = 'rgba(141, 116, 91, 0.22)';
        bgCtx.beginPath();
        bgCtx.ellipse(cx, cy, 34, 24, -0.15, 0, Math.PI * 2);
        bgCtx.fill();
        bgCtx.fillStyle = 'rgba(72, 56, 43, 0.72)';
        bgCtx.beginPath();
        bgCtx.ellipse(cx, cy, 8, 5.5, -0.2, 0, Math.PI * 2);
        bgCtx.fill();
      } else {
        for (let k = 0; k < 7; k++) {
          const ang = (k / 7) * Math.PI * 2 + n.x * 10;
          const dist = 4 + (k % 3) * 4.5;
          bgCtx.fillStyle = k % 2 ? 'rgba(182, 138, 72, 0.62)' : 'rgba(130, 101, 75, 0.45)';
          bgCtx.beginPath();
          bgCtx.arc(cx + Math.cos(ang) * dist, cy + Math.sin(ang) * dist * 0.75, 2.2, 0, Math.PI * 2);
          bgCtx.fill();
        }
      }
    }
  }

  function renderAnts(t) {
    if (glState) {
      const { gl, prog, vao, instBuf, instData, tex, uRes, uAtlas } = glState;
      for (let i = 0; i < ants.length; i++) {
        const p = evalAnt(ants[i], t);
        const o = i * 6;
        instData[o] = p.x * dpr;
        instData[o + 1] = p.y * dpr;
        instData[o + 2] = p.angle;
        instData[o + 3] = p.size * dpr;
        instData[o + 4] = p.frame;
        instData[o + 5] = p.row;
      }
      gl.viewport(0, 0, glCanvas.width, glCanvas.height);
      gl.clearColor(0, 0, 0, 0);
      gl.clear(gl.COLOR_BUFFER_BIT);
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.useProgram(prog);
      gl.uniform2f(uRes, glCanvas.width, glCanvas.height);
      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, tex);
      gl.uniform1i(uAtlas, 0);
      gl.bindBuffer(gl.ARRAY_BUFFER, instBuf);
      gl.bufferSubData(gl.ARRAY_BUFFER, 0, instData);
      gl.bindVertexArray(vao);
      gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, ants.length);
      gl.bindVertexArray(null);
    } else if (atlasImage) {
      const ctx = glCanvas.getContext('2d');
      if (!ctx) return;
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, width, height);
      for (let i = 0; i < ants.length; i++) {
        const p = evalAnt(ants[i], t);
        ctx.save();
        ctx.translate(p.x, p.y);
        ctx.rotate(p.angle);
        ctx.drawImage(
          atlasImage,
          p.frame * CELL,
          p.row * CELL,
          CELL,
          CELL,
          -p.size * 0.5,
          -p.size * 0.5,
          p.size,
          p.size,
        );
        ctx.restore();
      }
    }
  }

  function resize() {
    const r = stage.getBoundingClientRect();
    dpr = Math.min(2, devicePixelRatio || 1);
    width = Math.max(1, r.width);
    height = Math.max(1, r.height);
    bgCanvas.width = Math.round(width * dpr);
    bgCanvas.height = Math.round(height * dpr);
    glCanvas.width = Math.round(width * dpr);
    glCanvas.height = Math.round(height * dpr);
    paintFieldLayer();
    renderAnts(simTime);
  }

  function frame(now) {
    if (destroyed) return;
    const dt = lastNow ? Math.min(0.05, (now - lastNow) / 1000) : 0;
    lastNow = now;
    if (playing) simTime += dt;
    renderAnts(simTime);
    if (playing) raf = requestAnimationFrame(frame);
  }

  const img = new Image();
  img.src = '/web-motion/ant-atlas.webp';
  img.decode().then(() => {
    if (destroyed) return;
    atlasImage = img;
    glState = initWebGL2(img);
    if (badge) {
      badge.textContent = glState
        ? 'WebGL2 instanced quads · ant-atlas.webp (25×8)'
        : 'Canvas 2D fallback · ant-atlas.webp (25×8)';
    }
    resize();
    if (playing) raf = requestAnimationFrame(frame);
  }).catch(() => {
    if (badge) badge.textContent = 'ant-atlas.webp unavailable';
  });

  // Wire interactive toggles
  const scrimBtn = card.querySelector('[data-fg-scrim-toggle]');
  const haloBtn = card.querySelector('[data-fg-halo-toggle]');
  const playBtn = card.querySelector('[data-fg-play-toggle]');

  scrimBtn?.addEventListener('click', () => {
    const next = stage.dataset.scrim === 'off' ? 'on' : 'off';
    stage.dataset.scrim = next;
    scrimBtn.setAttribute('aria-pressed', next === 'on' ? 'true' : 'false');
    scrimBtn.textContent = next === 'on' ? 'Hero scrim: On' : 'Hero scrim: Off';
  });
  haloBtn?.addEventListener('click', () => {
    showHalos = !showHalos;
    haloBtn.setAttribute('aria-pressed', showHalos ? 'true' : 'false');
    haloBtn.textContent = showHalos ? 'Scent halos: On' : 'Scent halos: Off';
    paintFieldLayer();
  });
  playBtn?.addEventListener('click', () => {
    playing = !playing;
    playBtn.setAttribute('aria-pressed', playing ? 'true' : 'false');
    playBtn.textContent = playing ? 'Pause' : 'Play';
    if (playing) {
      lastNow = performance.now();
      raf = requestAnimationFrame(frame);
    } else {
      cancelAnimationFrame(raf);
    }
  });

  window.addEventListener('resize', resize, { passive: true });
  resize();

  return () => {
    destroyed = true;
    cancelAnimationFrame(raf);
    window.removeEventListener('resize', resize);
    if (glState) {
      glState.gl.getExtension('WEBGL_lose_context')?.loseContext();
    }
  };
}

// ===========================================================================
// 2. TinyScript Compare: Live WebGL Interference Wave Shader
// ===========================================================================
export function mountCompareInterferenceShader(card) {
  const stage = card.querySelector('.sb-compare-stage');
  const canvas = card.querySelector('[data-compare-canvas]');
  const badge = card.querySelector('[data-compare-badge]');
  if (!stage || !canvas) return () => {};

  let accentHex = '#2bb673';
  let accentRGB = hexToRGB(accentHex);
  let mx = 0.5;
  let my = 0.5;
  let playing = !REDUCED;
  let simTime = 1.6;
  let lastNow = 0;
  let destroyed = false;
  let raf = 0;

  const gl = canvas.getContext('webgl', { alpha: true, antialias: true });
  let glRefs = null;

  if (gl) {
    const vsSrc = 'attribute vec2 p; void main(){ gl_Position = vec4(p, 0.0, 1.0); }';
    const fsSrc = `
      precision mediump float;
      uniform vec2 u_res;
      uniform float u_time;
      uniform vec2 u_mouse;
      uniform float u_dark;
      uniform vec3 u_accent;
      void main() {
        vec2 uv = gl_FragCoord.xy / u_res;
        vec2 p = uv * 2.0 - 1.0;
        p.x *= u_res.x / max(u_res.y, 1.0);
        float t = u_time * 0.35;
        vec2 m = (u_mouse - 0.5) * 0.4;

        float d1 = length(p - vec2(-0.85 + m.x * 0.35, 0.08 + m.y * 0.35));
        float d2 = length(p - vec2( 0.85 - m.x * 0.35, -0.06 - m.y * 0.35));
        float w1 = sin(d1 * 15.0 - t * 2.2) * exp(-d1 * 0.85);
        float w2 = sin(d2 * 15.0 - t * 1.9) * exp(-d2 * 0.85);
        float field = w1 + w2;
        float contour = smoothstep(0.55, 0.92, abs(sin(field * 4.5)));
        float glow = smoothstep(-0.3, 1.0, field * 0.5 + 0.5);

        vec3 cYellow = vec3(0.941, 0.859, 0.310);
        vec3 cPine   = vec3(0.098, 0.302, 0.239);
        vec3 col = mix(cYellow, u_accent, smoothstep(0.18, 0.82, uv.x));
        col = mix(col, cPine, contour * 0.38);

        float alpha = (0.16 + 0.30 * contour + 0.12 * glow) * mix(1.0, 0.82, u_dark);
        alpha *= smoothstep(0.0, 0.18, uv.y) * smoothstep(1.0, 0.78, uv.y);
        gl_FragColor = vec4(col, alpha);
      }
    `;
    const compile = (type, src) => {
      const sh = gl.createShader(type);
      gl.shaderSource(sh, src);
      gl.compileShader(sh);
      return sh;
    };
    const prog = gl.createProgram();
    gl.attachShader(prog, compile(gl.VERTEX_SHADER, vsSrc));
    gl.attachShader(prog, compile(gl.FRAGMENT_SHADER, fsSrc));
    gl.linkProgram(prog);
    gl.useProgram(prog);
    const buf = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, buf);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    const loc = gl.getAttribLocation(prog, 'p');
    gl.enableVertexAttribArray(loc);
    gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);

    glRefs = {
      uRes: gl.getUniformLocation(prog, 'u_res'),
      uTime: gl.getUniformLocation(prog, 'u_time'),
      uMouse: gl.getUniformLocation(prog, 'u_mouse'),
      uDark: gl.getUniformLocation(prog, 'u_dark'),
      uAccent: gl.getUniformLocation(prog, 'u_accent'),
    };
    if (badge) badge.textContent = 'WebGL 1.0 fragment shader · live u_mouse & u_accent';
  } else if (badge) {
    badge.textContent = 'WebGL unavailable · CSS split radial fallback';
  }

  function resize() {
    const dpr = Math.min(devicePixelRatio || 1, 2);
    canvas.width = Math.max(1, Math.round(canvas.clientWidth * dpr));
    canvas.height = Math.max(1, Math.round(canvas.clientHeight * dpr));
    if (gl) gl.viewport(0, 0, canvas.width, canvas.height);
    draw();
  }

  function draw() {
    if (!gl || !glRefs) return;
    const isDark = document.documentElement.dataset.theme === 'dark' ? 1.0 : 0.0;
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.uniform2f(glRefs.uRes, canvas.width, canvas.height);
    gl.uniform1f(glRefs.uTime, simTime);
    gl.uniform2f(glRefs.uMouse, mx, my);
    gl.uniform1f(glRefs.uDark, isDark);
    gl.uniform3f(glRefs.uAccent, accentRGB[0], accentRGB[1], accentRGB[2]);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }

  function frame(now) {
    if (destroyed) return;
    const dt = lastNow ? Math.min(0.05, (now - lastNow) / 1000) : 0;
    lastNow = now;
    if (playing) simTime += dt;
    draw();
    if (playing) raf = requestAnimationFrame(frame);
  }

  const onMove = (e) => {
    const r = canvas.getBoundingClientRect();
    mx = (e.clientX - r.left) / Math.max(r.width, 1);
    my = 1 - (e.clientY - r.top) / Math.max(r.height, 1);
    if (!playing) draw();
  };
  const onTheme = () => draw();
  stage.addEventListener('pointermove', onMove, { passive: true });
  window.addEventListener('resize', resize, { passive: true });
  window.addEventListener('ta-theme-change', onTheme);

  card.querySelectorAll('[data-compare-accent]').forEach((btn) => {
    btn.addEventListener('click', () => {
      accentHex = btn.dataset.compareAccent;
      accentRGB = hexToRGB(accentHex);
      stage.style.setProperty('--demo-accent', accentHex);
      card.querySelectorAll('[data-compare-accent]').forEach((b) => {
        b.setAttribute('aria-pressed', b === btn ? 'true' : 'false');
      });
      draw();
    });
  });

  const playBtn = card.querySelector('[data-compare-play-toggle]');
  playBtn?.addEventListener('click', () => {
    playing = !playing;
    playBtn.setAttribute('aria-pressed', playing ? 'true' : 'false');
    playBtn.textContent = playing ? 'Pause' : 'Play';
    if (playing) {
      lastNow = performance.now();
      raf = requestAnimationFrame(frame);
    } else {
      cancelAnimationFrame(raf);
    }
  });

  resize();
  if (playing) {
    lastNow = performance.now();
    raf = requestAnimationFrame(frame);
  }

  return () => {
    destroyed = true;
    cancelAnimationFrame(raf);
    stage.removeEventListener('pointermove', onMove);
    window.removeEventListener('resize', resize);
    window.removeEventListener('ta-theme-change', onTheme);
    gl?.getExtension('WEBGL_lose_context')?.loseContext();
  };
}

// ===========================================================================
// 3. TinyScript Homepage: Rigged Amber-Tile Ant Grid (#preview-hero-shader)
// ===========================================================================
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
  for (const p of svg.querySelectorAll('#ant path')) {
    const chain = [];
    for (let el = p; el && el.id !== 'ant'; el = el.parentElement) {
      if (JOINTS.has(el.id)) chain.unshift(el.id);
    }
    parts.push({
      path: new Path2D(p.getAttribute('d')),
      fill: p.getAttribute('fill'),
      chain,
    });
  }
  return { parts, pivots };
}

export function mountAmberAntGrid(card) {
  const stage = card.querySelector('.sb-amber-stage');
  const canvas = card.querySelector('[data-amber-canvas]');
  if (!stage || !canvas) return () => {};
  const ctx = canvas.getContext('2d');
  if (!ctx) return () => {};

  const CELL = 80;
  const ANT_LENGTH = 46;
  const INK = '#302B28';
  const PINE = '#255E45';

  let antMod = null;
  let rig = null;
  let cells = [];
  let textGuard = null;
  let useGuard = true;
  let playing = !REDUCED;
  let width = 1;
  let height = 1;
  let dpr = 1;
  let mx = -9999;
  let my = -9999;
  let simTime = 3.2;
  let lastNow = 0;
  let raf = 0;
  let destroyed = false;

  const measureTextGuard = () => {
    const title = stage.querySelector('h3');
    const lede = stage.querySelector('p');
    if (!title) { textGuard = null; return; }
    const cr = canvas.getBoundingClientRect();
    const tr = title.getBoundingClientRect();
    const lr = lede ? lede.getBoundingClientRect() : tr;
    textGuard = {
      left: Math.min(tr.left, lr.left) - cr.left - 18,
      top: Math.min(tr.top, lr.top) - cr.top - 14,
      right: Math.max(tr.right, lr.right) - cr.left + 18,
      bottom: Math.max(tr.bottom, lr.bottom) - cr.top + 14,
    };
  };

  const buildCells = () => {
    if (!antMod) return;
    const { makeAnt, advance, BODY } = antMod;
    const antScale = ANT_LENGTH / BODY;
    const cols = Math.ceil(width / CELL) + 1;
    const rows = Math.ceil(height / CELL) + 1;
    const next = [];
    for (let row = 0; row < rows; row++) {
      for (let col = 0; col < cols; col++) {
        const seed = hashCell(col, row);
        const seed2 = hashCell(col + 17, row + 43);
        const seed3 = hashCell(col + 71, row + 13);
        if (seed < 0.48) continue;
        const cx = col * CELL + CELL * 0.5;
        const cy = row * CELL + CELL * 0.5;
        const heading = seed2 * 360;
        const period = 7.5 + seed2 * 6.5;
        const startAwake = cx > width * 0.48 && seed > 0.78;
        const body = makeAnt({
          x: cx,
          y: cy,
          heading,
          scale: antScale,
          seed: col * 31 + row * 17 + 1,
          tuck: startAwake ? 0 : 1,
          alpha: startAwake ? 1 : 0.44,
          target: {
            v: 0,
            w: startAwake ? (seed2 > 0.5 ? 165 : -165) : 0,
            tuck: startAwake ? 0 : 1,
            greet: startAwake ? 0.85 : 0,
            idle: startAwake ? 1 : 0,
            eat: 0,
            alpha: startAwake ? 1 : 0.44,
          },
        });
        advance(body, 0);
        if (startAwake) {
          for (let step = 0; step < 18; step++) advance(body, 1 / 30);
        }
        next.push({
          col,
          row,
          cx,
          cy,
          seed2,
          period,
          phaseOffset: startAwake ? 0.5 : seed3 * period,
          burstDur: 2.4 + seed3 * 1.1,
          flipDir: seed2 > 0.5 ? 1 : -1,
          nextFlip: 0.4 + seed3 * 0.4,
          awakeFrac: startAwake ? 1 : 0,
          body,
        });
      }
    }
    cells = next;
  };

  function resolveJoints(pose) {
    const out = {};
    for (const [id, pivot] of Object.entries(rig.pivots)) {
      const deg = pose?.[id] || 0;
      out[id] = { px: pivot[0], py: pivot[1], rad: (deg * Math.PI) / 180 };
    }
    return out;
  }

  function stepCell(cell, t, dt) {
    const a = cell.body;
    const dist = Math.hypot(cell.cx - mx, cell.cy - my);
    const pointerNear = dist < 135;
    const cycle = (t + cell.phaseOffset) % cell.period;
    const awake = pointerNear || cycle < cell.burstDur;

    cell.awakeFrac += ((awake ? 1 : 0) - cell.awakeFrac) * Math.min(1, dt * 6);
    if (awake) {
      cell.nextFlip -= dt;
      if (cell.nextFlip <= 0) {
        cell.flipDir = -cell.flipDir;
        cell.nextFlip = 0.55 + cell.seed2 * 0.55;
      }
      a.target.tuck = 0;
      a.target.alpha = 1;
      a.target.greet = pointerNear ? 1 : 0.7;
      a.target.idle = 1;
      a.target.w = cell.flipDir * (pointerNear ? 210 : 145);
      a.target.v = pointerNear ? 16 : 8;
    } else {
      a.target.tuck = 1;
      a.target.alpha = 0.44;
      a.target.greet = 0;
      a.target.idle = 0;
      a.target.w = 0;
      a.target.v = 0;
    }
    antMod.advance(a, dt);
    a.x = cell.cx;
    a.y = cell.cy;
  }

  function drawFrame(t, dt) {
    if (!rig || !antMod) return;
    const { CENTER } = antMod;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, width, height);

    // 1. Subtle orthogonal pine host-bus pulses gliding along 80px rows
    const rows = Math.ceil(height / CELL);
    for (let r = 0; r < rows; r++) {
      const rh = hashCell(r, 11);
      if (rh < 0.58) continue;
      const pulseX = (((t * (72 + rh * 90) + rh * 600) % (width + 240)) - 120);
      const grad = ctx.createLinearGradient(pulseX - 70, 0, pulseX + 70, 0);
      grad.addColorStop(0, 'rgba(25, 77, 61, 0)');
      grad.addColorStop(0.5, 'rgba(25, 77, 61, 0.095)');
      grad.addColorStop(1, 'rgba(25, 77, 61, 0)');
      ctx.fillStyle = grad;
      ctx.fillRect(pulseX - 70, r * CELL + 4, 140, CELL - 8);
    }

    for (const cell of cells) {
      if (dt > 0) stepCell(cell, t, dt);

      const a = cell.body;
      const aw = cell.awakeFrac;
      let headlineGuard = 1;
      if (useGuard && textGuard) {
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
        : 'rgba(150, 96, 8, 0.18)';
      ctx.stroke();
      ctx.clip();

      // 2. Rigged SVG presence ant posed by ant.mjs
      ctx.save();
      ctx.globalAlpha = cellMask * (0.28 + a.alpha * 0.52);
      ctx.translate(a.x, a.y);
      ctx.rotate(((a.heading + a.sway) * Math.PI) / 180);
      ctx.scale(a.scale, a.scale);
      ctx.translate(-CENTER[0], -CENTER[1]);
      const posed = resolveJoints(a.pose);
      for (const part of rig.parts) {
        ctx.save();
        for (const joint of part.chain) {
          const j = posed[joint];
          if (j && j.rad) {
            ctx.translate(j.px, j.py);
            ctx.rotate(j.rad);
            ctx.translate(-j.px, -j.py);
          }
        }
        ctx.fillStyle = part.fill === INK ? INK : part.fill === PINE ? PINE : part.fill;
        ctx.fill(part.path);
        ctx.restore();
      }
      ctx.restore();

      // 3. Diagonal amber glass sheen gradient over the tile
      const gloss = ctx.createLinearGradient(x0, y0, x0 + sz, y0 + sz);
      gloss.addColorStop(0, `rgba(255, 250, 210, ${(0.24 - aw * 0.12) * cellMask})`);
      gloss.addColorStop(0.45, 'rgba(255, 240, 175, 0)');
      gloss.addColorStop(1, `rgba(176, 118, 10, ${(0.10 - aw * 0.05) * cellMask})`);
      ctx.fillStyle = gloss;
      ctx.fillRect(x0, y0, sz, sz);
      ctx.restore();
    }
  }

  function resize() {
    const r = stage.getBoundingClientRect();
    dpr = Math.min(2, devicePixelRatio || 1);
    width = Math.max(1, r.width);
    height = Math.max(1, r.height);
    canvas.width = Math.round(width * dpr);
    canvas.height = Math.round(height * dpr);
    measureTextGuard();
    buildCells();
    drawFrame(simTime, 0);
  }

  function frame(now) {
    if (destroyed) return;
    const dt = lastNow ? Math.min(0.05, (now - lastNow) / 1000) : 0;
    lastNow = now;
    if (playing) simTime += dt;
    drawFrame(simTime, playing ? dt : 0);
    if (playing) raf = requestAnimationFrame(frame);
  }

  Promise.all([
    import('/web-ant/ant.mjs'),
    fetch('/ds/assets/ant-resting.svg').then((r) => r.text()),
  ]).then(([mod, svgText]) => {
    if (destroyed) return;
    antMod = mod;
    rig = buildAntRig(svgText);
    resize();
    if (playing) {
      lastNow = performance.now();
      raf = requestAnimationFrame(frame);
    }
  });

  const onMove = (e) => {
    const r = canvas.getBoundingClientRect();
    mx = e.clientX - r.left;
    my = e.clientY - r.top;
    if (!playing) drawFrame(simTime, 0);
  };
  const onLeave = () => { mx = -9999; my = -9999; };

  stage.addEventListener('pointermove', onMove, { passive: true });
  stage.addEventListener('pointerleave', onLeave, { passive: true });
  window.addEventListener('resize', resize, { passive: true });

  const guardBtn = card.querySelector('[data-amber-guard-toggle]');
  const playBtn = card.querySelector('[data-amber-play-toggle]');

  guardBtn?.addEventListener('click', () => {
    useGuard = !useGuard;
    stage.dataset.guardOutline = useGuard ? 'on' : 'off';
    guardBtn.setAttribute('aria-pressed', useGuard ? 'true' : 'false');
    guardBtn.textContent = useGuard ? 'Contrast guard: On' : 'Contrast guard: Off';
    drawFrame(simTime, 0);
  });
  playBtn?.addEventListener('click', () => {
    playing = !playing;
    playBtn.setAttribute('aria-pressed', playing ? 'true' : 'false');
    playBtn.textContent = playing ? 'Pause' : 'Play';
    if (playing) {
      lastNow = performance.now();
      raf = requestAnimationFrame(frame);
    } else {
      cancelAnimationFrame(raf);
    }
  });

  return () => {
    destroyed = true;
    cancelAnimationFrame(raf);
    stage.removeEventListener('pointermove', onMove);
    stage.removeEventListener('pointerleave', onLeave);
    window.removeEventListener('resize', resize);
  };
}
