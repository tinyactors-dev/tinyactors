// Shared choreography for /compare/<engine>/ pages:
// - Hero WebGL interference shader tinted by the competitor's --compare-accent
// - Docked frosted scroll rail below the site navbar
// - Scroll-reveal choreography and cursor-tracked card spotlights
// - Lazy loader for per-competitor interactive exhibits

const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;

function hexToRGB(hex) {
  const m = /^#?([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec((hex || '').trim());
  if (!m) return [0.169, 0.714, 0.451];
  return [parseInt(m[1], 16) / 255, parseInt(m[2], 16) / 255, parseInt(m[3], 16) / 255];
}

// 1. Hero WebGL Interference Shader
const heroCanvas = document.querySelector('#compare-shader');
const heroSection = heroCanvas?.closest('section');
if (heroCanvas) {
  const gl = heroCanvas.getContext('webgl', { alpha: true, antialias: true });
  if (gl) {
    const accentRGB = hexToRGB(heroCanvas.dataset.accent || '#2bb673');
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
      const s = gl.createShader(type);
      gl.shaderSource(s, src);
      gl.compileShader(s);
      return s;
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

    const uRes = gl.getUniformLocation(prog, 'u_res');
    const uTime = gl.getUniformLocation(prog, 'u_time');
    const uMouse = gl.getUniformLocation(prog, 'u_mouse');
    const uDark = gl.getUniformLocation(prog, 'u_dark');
    const uAccent = gl.getUniformLocation(prog, 'u_accent');

    let mx = 0.5;
    let my = 0.5;
    const resize = () => {
      const dpr = Math.min(devicePixelRatio || 1, 2);
      heroCanvas.width = heroCanvas.clientWidth * dpr;
      heroCanvas.height = heroCanvas.clientHeight * dpr;
      gl.viewport(0, 0, heroCanvas.width, heroCanvas.height);
    };
    resize();
    addEventListener('resize', resize, { passive: true });
    heroSection?.addEventListener('pointermove', (e) => {
      const r = heroCanvas.getBoundingClientRect();
      mx = (e.clientX - r.left) / Math.max(r.width, 1);
      my = 1 - (e.clientY - r.top) / Math.max(r.height, 1);
    }, { passive: true });

    const drawShader = (now) => {
      gl.clearColor(0, 0, 0, 0);
      gl.clear(gl.COLOR_BUFFER_BIT);
      gl.uniform2f(uRes, heroCanvas.width, heroCanvas.height);
      gl.uniform1f(uTime, reduced ? 1.2 : now * 0.001);
      gl.uniform2f(uMouse, mx, my);
      gl.uniform1f(uDark, document.documentElement.dataset.theme === 'dark' ? 1.0 : 0.0);
      gl.uniform3f(uAccent, accentRGB[0], accentRGB[1], accentRGB[2]);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      if (!reduced) requestAnimationFrame(drawShader);
    };
    requestAnimationFrame(drawShader);
  }
}

// 2. Cursor Spotlight & Subtle Tilt on Diptychs and Verdict Plates
document.querySelectorAll('[data-spotlight]').forEach((el) => {
  el.addEventListener('pointermove', (e) => {
    const r = el.getBoundingClientRect();
    el.style.setProperty('--mx', `${e.clientX - r.left}px`);
    el.style.setProperty('--my', `${e.clientY - r.top}px`);
    if (el.hasAttribute('data-tilt') && !reduced) {
      const nx = (e.clientX - r.left) / r.width - 0.5;
      const ny = (e.clientY - r.top) / r.height - 0.5;
      el.style.transform = `translateY(-4px) rotateX(${(-ny * 4).toFixed(2)}deg) rotateY(${(nx * 5).toFixed(2)}deg)`;
    }
  }, { passive: true });
  el.addEventListener('pointerleave', () => {
    if (el.hasAttribute('data-tilt')) el.style.transform = '';
  });
});

// 3. Docked Frosted Scroll Rail + Scroll Reveal Choreography
const rail = document.querySelector('#compare-rail');
const siteHeader = document.querySelector('body > header, .site-header, header');
const syncRailTop = () => {
  if (rail && siteHeader) {
    const h = Math.round(siteHeader.getBoundingClientRect().height);
    rail.style.setProperty('--rail-top', `${h}px`);
  }
};
syncRailTop();
addEventListener('resize', syncRailTop, { passive: true });

const stepLinks = Array.from(document.querySelectorAll('.compare-rail__step'));
const chapters = stepLinks
  .map((a) => ({ id: a.dataset.step, el: document.querySelector(`#${a.dataset.step}`) }))
  .filter((c) => c.el);

const onScroll = () => {
  const max = Math.max(document.documentElement.scrollHeight - innerHeight, 1);
  const pct = Math.min(Math.max((scrollY / max) * 100, 0), 100);
  if (rail) {
    rail.style.setProperty('--scroll-pct', pct.toFixed(1) + '%');
    rail.classList.toggle('is-visible', scrollY > 420);
    let active = chapters[0]?.id || 'what';
    for (const c of chapters) {
      if (c.el.getBoundingClientRect().top <= innerHeight * 0.42) active = c.id;
    }
    rail.dataset.chapter = active;
    stepLinks.forEach((a) => a.classList.toggle('is-active', a.dataset.step === active));
  }
};
addEventListener('scroll', onScroll, { passive: true });
onScroll();

const reveals = document.querySelectorAll('.compare-reveal');
if (!reduced && 'IntersectionObserver' in window) {
  const io = new IntersectionObserver((entries) => {
    for (const en of entries) {
      if (en.isIntersecting) {
        en.target.classList.add('is-in');
        io.unobserve(en.target);
      }
    }
  }, { threshold: 0.1, rootMargin: '0px 0px -24px 0px' });
  reveals.forEach((el) => io.observe(el));
} else {
  reveals.forEach((el) => el.classList.add('is-in'));
}

// 4. Lazy-load competitor-specific interactive exhibit when mounted
const exhibits = document.querySelectorAll('[data-exhibit]');
if (exhibits.length > 0) {
  const selfURL = new URL(import.meta.url);
  const modURL = new URL('./compare-exhibits.mjs' + selfURL.search, selfURL);
  import(modURL.href).then(({ mountExhibit }) => {
    exhibits.forEach((el) => mountExhibit(el, { reduced }));
  });
}
