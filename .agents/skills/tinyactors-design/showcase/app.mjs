import {
  mountFieldGuideAnthill,
  mountCompareInterferenceShader,
  mountAmberAntGrid,
} from './shaders.mjs';

const state = {
  catalog: null,
  route: (location.hash || '#overview').slice(1) || 'overview',
  theme: 'light',
  profile: 'tinyactors',
  obeliskFrame: 0,
  cleanups: [],
};

const NAV_STATIC = [
  {
    group: 'Start here',
    items: [
      { id: 'overview', label: 'Overview & Map', pill: null },
    ],
  },
  {
    group: 'Depth, 3D & Perspective',
    items: [
      { id: 'shaders', label: 'Shaders & Procedural', pill: ['gem', 'Live'] },
      { id: 'depth-exploded', label: 'Exploded & Mailbox Stack', pill: ['gem', '3D'] },
      { id: 'depth-pcb', label: 'Tilted PCB & C4 Dive', pill: ['gem', '3D'] },
      { id: 'depth-sketches', label: '12 Depth Sketches', pill: ['gem', 'Sketches'] },
      { id: 'depth-obelisk', label: 'Dark Stage & 3D Obelisk', pill: ['ts', 'TinyScript'] },
      { id: 'depth-paper', label: 'Paper Levels, DoF & Gens', pill: ['gem', 'Depth'] },
    ],
  },
  {
    group: 'Foundations & Tokens',
    items: [
      { id: 'tokens-colors', label: 'Colors & Brand Registers', pill: ['new', 'Profiles'] },
      { id: 'tokens-gradients', label: 'Atmospheric Washes', pill: ['new', 'Tokens'] },
      { id: 'tokens-type', label: 'Typography & Voice', pill: null },
      { id: 'tokens-radii', label: 'Radii & Drafting Rules', pill: ['new', '6px'] },
    ],
  },
  {
    group: 'Site Kit (website/kit/)',
    items: [
      { id: 'kit-controls', label: 'Segmented Tabs & Popovers', pill: ['new', 'Kit'] },
      { id: 'kit-disclosure', label: 'Disclosure & Wire Cards', pill: ['new', 'Kit'] },
      { id: 'kit-boards', label: 'Mosaic Status Board', pill: ['new', 'Kit'] },
      { id: 'kit-bars', label: 'Ruled & Stacked Bars', pill: ['new', 'Kit'] },
      { id: 'kit-instrument', label: 'Instrument Plate & Seq', pill: ['new', 'Kit'] },
    ],
  },
];

const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

function toast(title, msg = '') {
  const host = document.getElementById('sbToastHost');
  const el = document.createElement('div');
  el.className = 'ta-toast';
  el.style.setProperty('--c', 'var(--accent)');
  el.innerHTML = `<span class="ta-toast__mark"></span><div><div class="ta-toast__title">${esc(title)}</div>${msg ? `<div class="ta-toast__msg">${esc(msg)}</div>` : ''}</div>`;
  host.appendChild(el);
  setTimeout(() => el.remove(), 2200);
}

function copyText(text, label) {
  navigator.clipboard?.writeText(text).then(
    () => toast('Copied', label || text),
    () => toast('Value', text),
  );
}

function syncThemeToIframes() {
  document.querySelectorAll('iframe[data-ds-frame]').forEach((f) => {
    try { f.contentWindow?.postMessage({ type: 'ta-theme', theme: state.theme }, '*'); } catch {}
  });
}

function setTheme(theme) {
  state.theme = theme;
  if (theme === 'dark') document.documentElement.setAttribute('data-theme', 'dark');
  else document.documentElement.removeAttribute('data-theme');
  const btn = document.getElementById('sbThemeBtn');
  btn.textContent = theme === 'dark' ? 'Light' : 'Dark';
  btn.setAttribute('aria-pressed', String(theme === 'dark'));
  syncThemeToIframes();
  window.dispatchEvent(new CustomEvent('ta-theme-change', { detail: { theme } }));
}

function setProfile(profile) {
  state.profile = profile;
  document.documentElement.dataset.profile = profile;
  const icon = document.getElementById('sbBrandIcon');
  const word = document.getElementById('sbBrandWord');
  if (profile === 'tinyscript') {
    icon.src = '/brand-ts/logo-mark.svg';
    word.textContent = 'tinyscript';
  } else {
    icon.src = '/ds/assets/logo-mark.svg';
    word.textContent = 'tinyactors';
  }
  document.querySelectorAll('#sbProfileSeg button').forEach((b) => {
    b.setAttribute('aria-pressed', String(b.dataset.profileSet === profile));
  });
}

function cardURL(url) {
  const sep = url.includes('?') ? '&' : '?';
  return `${url}${sep}theme=${state.theme}`;
}

function renderIframeCard(card, extraHeight = 0) {
  const h = Math.max(card.height + extraHeight, 180);
  const prompts = Object.entries(card.prompts || {});
  const promptBlock = prompts.length
    ? `<details class="sb-specimen__docs"><summary><span>Usage notes &amp; props (${prompts.map(([k]) => k).join(', ')})</span><span>${esc(card.relPath)}</span></summary><pre>${esc(prompts.map(([k, v]) => `## ${k}\n${v.trim()}`).join('\n\n'))}</pre></details>`
    : '';
  return `
    <article class="sb-specimen">
      <div class="sb-specimen__bar">
        <div class="sb-specimen__title">
          <strong>${esc(card.name)}</strong>
          <span>${esc(card.subtitle)}</span>
        </div>
        <div class="sb-specimen__actions">
          <span>${card.width}×${card.height}</span>
          <a class="ta-btn ta-btn--ghost ta-btn--sm" href="${esc(cardURL(card.url))}" target="_blank" rel="noopener">Open standalone ↗</a>
        </div>
      </div>
      <div class="sb-specimen__frame-wrap">
        <iframe data-ds-frame src="${esc(cardURL(card.url))}" style="height:${h}px" title="${esc(card.name)}" loading="lazy"></iframe>
      </div>
      ${promptBlock}
    </article>`;
}

function renderOverview() {
  const c = state.catalog;
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta">
        <span>ORB SHOWCASE PORTAL</span><span>·</span>
        <span>${c.guidelines.length} guideline cards</span><span>·</span>
        <span>${c.componentCards.length} component cards</span><span>·</span>
        <span>19 site-kit modules</span>
      </div>
      <h1>One browsable home for <em>tinyactors</em> &amp; <em>tinyscript</em></h1>
      <p>Every token, atmospheric wash, depth plate, exploded 3D component, and production site-kit widget in one live portal. Switch the brand register or Dark/Light theme in the top bar—every embedded card updates live.</p>
    </div>

    <div class="sb-stat-strip">
      <div class="sb-stat">
        <span class="sb-stat__val">${c.guidelines.length + c.componentCards.length}</span>
        <span class="sb-stat__lbl">Live @dsCard specimens</span>
        <span class="sb-stat__sub">Auto-discovered from skill</span>
      </div>
      <div class="sb-stat">
        <span class="sb-stat__val">14</span>
        <span class="sb-stat__lbl">Depth &amp; 3D views</span>
        <span class="sb-stat__sub">Exploded, PCB tilt, 12 sketches</span>
      </div>
      <div class="sb-stat">
        <span class="sb-stat__val">19</span>
        <span class="sb-stat__lbl">Production site-kit modules</span>
        <span class="sb-stat__sub">website/kit/components/*.mjs</span>
      </div>
      <div class="sb-stat">
        <span class="sb-stat__val">3</span>
        <span class="sb-stat__lbl">Brand registers</span>
        <span class="sb-stat__sub">Vellum · Field Guide · TinyScript</span>
      </div>
    </div>

    <section class="sb-sec">
      <div class="sb-sec__head">
        <h2>Depth &amp; 3D perspective primitives</h2>
        <span>Spatial views for memory, queues, architecture, and live exhibits</span>
      </div>
      <div class="sb-grid-3">
        <a class="sb-jump-card" href="#depth-exploded">
          <div class="sb-jump-card__top"><h3>ExplodedLayout &amp; MailboxStack</h3><span class="sb-pill sb-pill--gem">3D</span></div>
          <p>Interactive axonometric struct layers that collapse on click, paired with a receding 3D perspective mailbox queue.</p>
          <code>memory-depth.card.html</code>
        </a>
        <a class="sb-jump-card" href="#depth-pcb">
          <div class="sb-jump-card__top"><h3>Tilted PCB &amp; C4 Dive</h3><span class="sb-pill sb-pill--gem">3D</span></div>
          <p>3D extruded chip blocks on an angled PCB that flatten on hover, plus click-to-zoom architectural layers.</p>
          <code>architecture-depth.card.html</code>
        </a>
        <a class="sb-jump-card" href="#depth-sketches">
          <div class="sb-jump-card__top"><h3>12 Depth &amp; Perspective Sketches</h3><span class="sb-pill sb-pill--gem">Sketches</span></div>
          <p>Vellum overlays, crop-mark generations, memory hierarchy latency, DoF spotlight, lift, orbitable 3D struct, parallax.</p>
          <code>explorations/Depth Sketches.html</code>
        </a>
      </div>
    </section>

    <section class="sb-sec">
      <div class="sb-sec__head">
        <h2>Production exhibits &amp; site kit</h2>
        <span>Shipped in website/, website/kit/, and website/sites/tinyscript/</span>
      </div>
      <div class="sb-grid-3">
        <a class="sb-jump-card" href="#shaders">
          <div class="sb-jump-card__top"><h3>Shaders &amp; Procedural Surfaces</h3><span class="sb-pill sb-pill--gem">Live</span></div>
          <p>WebGL2 anthill sprite-atlas backdrop + hero scrim, live WebGL interference waves, amber-tile rigged ant grid, and utility gradients.</p>
          <code>anthill/renderer.mjs · compare.mjs · home.mjs</code>
        </a>
        <a class="sb-jump-card" href="#depth-obelisk">
          <div class="sb-jump-card__top"><h3>Dark Stage &amp; 3D Obelisk</h3><span class="sb-pill sb-pill--ts">TinyScript</span></div>
          <p>Deep umber exhibit canvas (<code>.ta-stage--dark</code>) with radial pine/yellow washes, 3D isometric rings, and click-to-zoom slow-mo cutaways.</p>
          <code>tinyscript/components/home.mjs</code>
        </a>
        <a class="sb-jump-card" href="#tokens-gradients">
          <div class="sb-jump-card__top"><h3>Atmospheric Washes</h3><span class="sb-pill sb-pill--new">Tokens</span></div>
          <p>Tokenized radial glows, drafting grids, 15px dot canvases, hero scrims, diagonal gap hatches, cursor spotlights, and frosted mood sheets.</p>
          <code>tokens/effects.css + profiles/</code>
        </a>
        <a class="sb-jump-card" href="#kit-controls">
          <div class="sb-jump-card__top"><h3>Site Kit Interactive Patterns</h3><span class="sb-pill sb-pill--new">Kit</span></div>
          <p>Unified segmented selector, native source &amp; glossary popovers, mosaic status boards, &lt;more&gt; drawers, and ruled bars.</p>
          <code>website/kit/components/*.mjs</code>
        </a>
      </div>
    </section>
  </div>`;
}

function renderShaders() {
  const swatches = [
    { name: 'QuickJS-WASI', hex: '#2bb673' },
    { name: 'djs', hex: '#c84b31' },
    { name: 'V8 Isolates', hex: '#4c8bf5' },
    { name: 'QuickJS-ng', hex: '#b48ead' },
    { name: 'Pine', hex: '#194d3d' },
  ];
  const mosaicPalette = [
    '#1F6F50', '#1F6F50', '#1F6F50', '#D9822B', '#1F6F50', '#1F6F50', '#64748B', '#1F6F50',
    '#1F6F50', '#1F6F50', '#D9822B', '#1F6F50', '#1F6F50', '#1F6F50', '#1F6F50', '#64748B',
    '#1F6F50', '#CBD5E1', '#1F6F50', '#1F6F50', '#1F6F50', '#D9822B', '#1F6F50', '#1F6F50',
  ];
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--gem">Live Shaders</span><span>tinyactors.dev + tinyscript.tinyactors.dev + website/kit/</span></div>
      <h1>Shaders, scrims &amp; procedural surfaces</h1>
      <p>Real GPU shaders, procedural canvases, directional hero scrims, and functional CSS gradient masks running across the Tinyactors and TinyScript sites. Toggle scrims, accents, dark mode, and pointer movement to inspect every layer.</p>
    </div>

    <article class="sb-shader-card" id="shaderFieldGuide">
      <div class="sb-shader-head">
        <div class="sb-shader-head__title">
          <h2>Field Guide Anthill Backdrop, GPU Atlas Shader &amp; Hero Scrim</h2>
          <code>website/examples/anthill/renderer.mjs + layout.css</code>
        </div>
        <div class="sb-shader-controls">
          <button type="button" class="sb-shader-toggle" data-fg-scrim-toggle aria-pressed="true">Hero scrim: On</button>
          <button type="button" class="sb-shader-toggle" data-fg-halo-toggle aria-pressed="true">Scent halos: On</button>
          <button type="button" class="sb-shader-toggle" data-fg-play-toggle aria-pressed="true">Pause</button>
        </div>
      </div>
      <div class="sb-fg-stage" data-scrim="on">
        <canvas class="sb-fg-stage__canvas" data-fg-bg></canvas>
        <canvas class="sb-fg-stage__canvas" data-fg-gl></canvas>
        <div class="sb-fg-stage__scrim" aria-hidden="true"></div>
        <div class="sb-fg-stage__copy">
          <h3>Millions of statechart actors in one block of memory</h3>
          <p>Toggle the directional hero scrim above to see how <code>--field-hero-scrim</code> protects headline contrast over the live WebGL2 sprite-atlas colony and ochre scent halos.</p>
        </div>
        <span class="sb-fg-stage__badge" data-fg-badge>Loading ant-atlas.webp…</span>
      </div>
      <div class="sb-shader-foot">
        <span>Layers: <code>--field-hero-glow</code> &rarr; ochre radial scent halos (<code>--field-scent-halo</code>) &rarr; WebGL2 instanced quads sampling <code>ant-atlas.webp</code> (25&times;8) &rarr; <code>--field-hero-scrim</code> (90° left mask + 0° vertical edge feather).</span>
      </div>
    </article>

    <article class="sb-shader-card" id="shaderCompare">
      <div class="sb-shader-head">
        <div class="sb-shader-head__title">
          <h2>TinyScript Compare: Live WebGL Interference Wave Shader</h2>
          <code>website/sites/tinyscript/components/compare.mjs</code>
        </div>
        <div class="sb-shader-controls">
          ${swatches.map((s, idx) => `<button type="button" class="sb-shader-swatch" style="--sw:${s.hex}" data-compare-accent="${s.hex}" aria-pressed="${idx === 0 ? 'true' : 'false'}"><i></i>${esc(s.name)}</button>`).join('')}
          <button type="button" class="sb-shader-toggle" data-compare-play-toggle aria-pressed="true">Pause</button>
        </div>
      </div>
      <div class="sb-compare-stage" style="--demo-accent:#2bb673">
        <canvas class="sb-compare-stage__canvas" data-compare-canvas></canvas>
        <div class="sb-compare-stage__sheet">
          <h3>Two phase-shifted wave sources blended across Signal Yellow, Pine, and competitor accent</h3>
          <p>Move your pointer across the canvas to steer <code>u_mouse</code>. Switch accents above or toggle Dark Mode in the top bar to see <code>u_accent</code> and <code>u_dark</code> react live.</p>
        </div>
        <span class="sb-stage-badge" data-compare-badge>Initializing WebGL…</span>
      </div>
      <div class="sb-shader-foot">
        <span>GLSL fragment shader: <code>sin(d1*15 - t*2.2)*exp(-d1*0.85) + sin(d2*15 - t*1.9)*exp(-d2*0.85)</code> with sine contour lines and smooth vertical edge feathering over the Compare split-radial CSS wash.</span>
      </div>
    </article>

    <article class="sb-shader-card" id="shaderAmberGrid">
      <div class="sb-shader-head">
        <div class="sb-shader-head__title">
          <h2>TinyScript Homepage: Rigged Amber-Tile Ant Grid</h2>
          <code>website/sites/tinyscript/components/home.mjs + ant.mjs</code>
        </div>
        <div class="sb-shader-controls">
          <button type="button" class="sb-shader-toggle" data-amber-guard-toggle aria-pressed="true">Contrast guard: On</button>
          <button type="button" class="sb-shader-toggle" data-amber-play-toggle aria-pressed="true">Pause</button>
        </div>
      </div>
      <div class="sb-amber-stage" data-guard-outline="off">
        <canvas class="sb-amber-stage__canvas" data-amber-canvas></canvas>
        <div class="sb-amber-stage__copy">
          <h3>Hibernating amber sessions that wake on demand</h3>
          <p>Move your pointer across the Signal Yellow drafting grid to wake tucked ants with the real planted-foot alternating tripod gait (<code>ant.mjs</code>) inside diagonal-sheen amber tiles.</p>
        </div>
      </div>
      <div class="sb-shader-foot">
        <span>Layers: <code>--signal-yellow</code> + <code>--signal-grid</code> (40px) &rarr; gliding pine bus-pulse linear gradients &rarr; 80px amber resin tiles with diagonal glass sheen &rarr; rigged SVG presence ants + 52px headline contrast guard.</span>
      </div>
    </article>

    <section class="sb-sec">
      <div class="sb-sec__head">
        <h2>Functional utility gradients (kit &amp; devtools)</h2>
        <span>Purposeful gradients that signal overflow, protect dense overlays, and hatch empty memory</span>
      </div>
      <div class="sb-grid-3">
        <div class="sb-demo-box">
          <h3>Code-block scroll shadows</h3>
          <p style="margin:0;font-size:13px;color:var(--fg-2)">Scroll horizontally below: <code>background-attachment: local, scroll</code> reveals edge shadows only where overflow exists.</p>
          <pre class="sb-scroll-code">ta_host_send(&amp;host, &amp;(ta_send_params){ .target = order_id, .event = "order.paid", .payload = cbor_bytes, .delay_ms = 0, .traceparent = span_ctx });</pre>
          <code style="font-size:11.5px;color:var(--fg-3)">website/kit/style/sections.css</code>
        </div>
        <div class="sb-demo-box">
          <h3>Board header legibility scrim</h3>
          <p style="margin:0;font-size:13px;color:var(--fg-2)">Vertical translucent paper scrim + text halo keeps collapsed mosaic tallies readable over colored cells.</p>
          <div class="sb-board-scrim-demo">
            <div class="sb-board-scrim-mosaic" aria-hidden="true">${mosaicPalette.map((c) => `<i style="background:${c}"></i>`).join('')}</div>
            <div class="sb-board-scrim-head">
              <span style="font:500 11px/1 var(--font-mono);color:var(--fg-2)">SEC-12 · EXPRESSIONS</span>
              <strong style="font:500 17px/1.2 var(--font-display);align-self:center">Runtime evaluation</strong>
              <span style="font:500 12px/1 var(--font-mono)">19 / 24 passing · 79%</span>
            </div>
          </div>
          <code style="font-size:11.5px;color:var(--fg-3)">website/kit/style/board.css</code>
        </div>
        <div class="sb-demo-box">
          <h3>Diagonal gap hatch (<code>--hatch-gap</code>)</h3>
          <p style="margin:0;font-size:13px;color:var(--fg-2)">135° hairline hatch distinguishes unallocated memory slots and idle timeline gaps from live segments.</p>
          <div class="sb-hatch-bar">
            <div class="sb-hatch-seg sb-hatch-seg--pine">active · 28%</div>
            <div class="sb-hatch-seg sb-hatch-seg--gap">gap · 18%</div>
            <div class="sb-hatch-seg">mailbox · 32%</div>
            <div class="sb-hatch-seg sb-hatch-seg--gap">free · 22%</div>
          </div>
          <code style="font-size:11.5px;color:var(--fg-3)">tokens/effects.css (--hatch-gap)</code>
        </div>
      </div>
    </section>
  </div>`;
}

function renderDepthExploded() {
  const card = state.catalog.componentCards.find((c) => c.relPath.endsWith('memory-depth.card.html'));
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--gem">3D</span><span>components/memory/ExplodedLayout.jsx &amp; MailboxStack.jsx</span></div>
      <h1>Exploded axonometric &amp; receding mailbox</h1>
      <p>Click the exploded struct on the left to collapse and expand its layers in 3D space. On the right, live messages enter from the foreground and recede by age.</p>
    </div>
    ${card ? renderIframeCard(card, 36) : '<p>Card not found.</p>'}
  </div>`;
}

function renderDepthPCB() {
  const card = state.catalog.componentCards.find((c) => c.relPath.endsWith('architecture-depth.card.html'));
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--gem">3D</span><span>components/architecture/ArchDiagram.jsx</span></div>
      <h1>Tilted 3D PCB board &amp; C4 zoom dive</h1>
      <p>Top: click the pine-highlighted <code>ingest</code> block to zoom inside its components and return via the breadcrumb. Bottom: hover the 3D extruded PCB board to flatten it back to plan view.</p>
    </div>
    ${card ? renderIframeCard(card, 40) : '<p>Card not found.</p>'}
  </div>`;
}

function renderDepthSketches() {
  const exp = state.catalog.explorations[0];
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--gem">Sketches</span><span>explorations/Depth Sketches.html</span></div>
      <h1>Twelve depth &amp; perspective studies</h1>
      <p>The exploration notebook behind <code>ta-paper-*</code>, <code>ta-dof</code>, <code>ta-gens</code>, <code>ExplodedLayout</code>, <code>MailboxStack</code>, and <code>ArchDiagram tilt</code>—including drag-to-orbit 3D structs and hover-lifted traces.</p>
    </div>
    <article class="sb-specimen">
      <div class="sb-specimen__bar">
        <div class="sb-specimen__title"><strong>Depth Sketches.html</strong><span>All 12 interactive studies (drag #10 to orbit, hover #1/#2/#6/#9, click #7/#12)</span></div>
        <div class="sb-specimen__actions"><a class="ta-btn ta-btn--ghost ta-btn--sm" href="${esc(cardURL(exp.url))}" target="_blank" rel="noopener">Open full page ↗</a></div>
      </div>
      <div class="sb-specimen__frame-wrap">
        <iframe data-ds-frame src="${esc(cardURL(exp.url))}" style="height:2400px" title="Depth Sketches"></iframe>
      </div>
    </article>
  </div>`;
}

function renderDepthObelisk() {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--ts">TinyScript</span><span>.ta-stage--dark · tinyscript/components/home.mjs + compare-exhibits.mjs</span></div>
      <h1>Dark instrument stage &amp; 3D isometric obelisk</h1>
      <p>The <code>.ta-stage--dark</code> frame pairs deep umber (<code>--stage-dark</code>) and subtle radial pine/signal washes with HiDPI 2D-projected 3D isometric geometry, interactive sliders, and click-to-zoom slow-motion cutaways.</p>
    </div>

    <div class="ta-stage--dark">
      <div class="ta-stage--dark__bar">
        <strong style="font:500 16px/1.2 var(--font-display);color:var(--vellum-50)">1M-session density &amp; switching obelisk</strong>
        <div class="sb-obelisk-controls">
          <label>Sessions: <input id="obSlider" type="range" min="1" max="100" value="64"> <span id="obCount">100,000</span></label>
          <button type="button" class="sb-obelisk-btn" id="obZoomBtn" aria-pressed="false">Slow-mo ring zoom</button>
          <button type="button" class="sb-obelisk-btn" id="obPauseBtn" aria-pressed="false">Pause</button>
        </div>
      </div>
      <div class="sb-obelisk-canvas-wrap">
        <canvas id="obCanvas"></canvas>
        <div class="ta-stage--dark__tip sb-obelisk-tip" id="obTip">
          <b>tinyscript · C11 arena</b>
          <div>3.38 µs / switch · ~1.4 KiB idle</div>
          <div style="color:var(--signal-mint);margin-top:3px">Click canvas or toggle Slow-mo zoom</div>
        </div>
      </div>
      <div class="sb-obelisk-foot">
        <span>Class: .ta-stage--dark · Tokens: --stage-dark, --stage-glow-pine, --stage-glow-signal</span>
        <span>Primitives: isometric cube rings · perspective obelisk · frosted readout</span>
      </div>
    </div>
  </div>`;
}

function mountObeliskCanvas() {
  const cv = document.getElementById('obCanvas');
  if (!cv) return;
  const slider = document.getElementById('obSlider');
  const countEl = document.getElementById('obCount');
  const zoomBtn = document.getElementById('obZoomBtn');
  const pauseBtn = document.getElementById('obPauseBtn');
  const tip = document.getElementById('obTip');

  let playing = true;
  let zoomed = false;
  let zoomP = 0;
  let t = 0;

  const rings = [
    { name: 'tinyscript', color: '#f0db4f', glow: 'rgba(240,219,79,0.34)', speed: 1.55, yFrac: 0.72, rx: 145, ry: 34, us: '3.38 µs' },
    { name: 'djs (WASM)', color: '#f2b891', glow: 'rgba(242,184,145,0.28)', speed: 0.42, yFrac: 0.50, rx: 122, ry: 28, us: '28.0 µs' },
    { name: 'quickjs-wasi', color: '#86c4ab', glow: 'rgba(134,196,171,0.26)', speed: 0.24, yFrac: 0.30, rx: 98, ry: 22, us: '61.5 µs' },
  ];

  const updateCount = () => {
    const v = Number(slider.value);
    const n = Math.round(Math.pow(10, 2 + (v / 100) * 4));
    countEl.textContent = n.toLocaleString('en-US');
  };
  slider.addEventListener('input', updateCount);
  updateCount();

  const toggleZoom = () => {
    zoomed = !zoomed;
    zoomBtn.setAttribute('aria-pressed', String(zoomed));
    tip.innerHTML = zoomed
      ? '<b>Slow-mo gate cutaway</b><div>Comparing 1 session swap on shared 0..28 µs ruler</div><div style="color:var(--signal-yellow);margin-top:3px">Click canvas to return to obelisk</div>'
      : '<b>tinyscript · C11 arena</b><div>3.38 µs / switch · ~1.4 KiB idle</div><div style="color:var(--signal-mint);margin-top:3px">Click canvas or toggle Slow-mo zoom</div>';
  };
  zoomBtn.addEventListener('click', toggleZoom);
  cv.addEventListener('click', toggleZoom);
  pauseBtn.addEventListener('click', () => {
    playing = !playing;
    pauseBtn.textContent = playing ? 'Pause' : 'Play';
    pauseBtn.setAttribute('aria-pressed', String(!playing));
  });

  let last = performance.now();
  const draw = (now) => {
    if (!document.body.contains(cv)) return;
    const dt = Math.min(0.05, (now - last) / 1000);
    last = now;
    if (playing) t += dt;
    zoomP += ((zoomed ? 1 : 0) - zoomP) * Math.min(1, dt * 7);

    const dpr = Math.min(devicePixelRatio || 1, 2);
    const W = cv.clientWidth || 720;
    const H = cv.clientHeight || 360;
    if (cv.width !== W * dpr || cv.height !== H * dpr) {
      cv.width = W * dpr;
      cv.height = H * dpr;
    }
    const ctx = cv.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, W, H);

    ctx.strokeStyle = 'rgba(241, 230, 210, 0.045)';
    ctx.lineWidth = 1;
    for (let x = 24; x < W; x += 36) {
      ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, H); ctx.stroke();
    }

    const cx = W * 0.48;
    const density = 0.4 + (Number(slider.value) / 100) * 0.6;

    if (zoomP < 0.98) {
      ctx.save();
      ctx.globalAlpha = 1 - zoomP;
      const yBase = H * 0.86;
      const yPeak = H * 0.14;

      for (const r of rings) {
        const y = H * r.yFrac;
        ctx.beginPath();
        ctx.ellipse(cx, y, r.rx, r.ry, 0, Math.PI, Math.PI * 2);
        ctx.strokeStyle = r.glow;
        ctx.lineWidth = 2;
        ctx.stroke();
      }

      const bW = 28 * density + 14;
      const tW = 10;
      ctx.beginPath();
      ctx.moveTo(cx, yPeak);
      ctx.lineTo(cx - tW, yPeak + 14);
      ctx.lineTo(cx - bW, yBase);
      ctx.lineTo(cx, yBase + 16);
      ctx.closePath();
      ctx.fillStyle = '#1e2c24';
      ctx.fill();
      ctx.strokeStyle = 'rgba(134,196,171,0.35)';
      ctx.stroke();

      ctx.beginPath();
      ctx.moveTo(cx, yPeak);
      ctx.lineTo(cx + tW, yPeak + 14);
      ctx.lineTo(cx + bW, yBase);
      ctx.lineTo(cx, yBase + 16);
      ctx.closePath();
      ctx.fillStyle = '#16201a';
      ctx.fill();
      ctx.strokeStyle = 'rgba(240,219,79,0.28)';
      ctx.stroke();

      for (const r of rings) {
        const y = H * r.yFrac;
        ctx.beginPath();
        ctx.ellipse(cx, y, r.rx, r.ry, 0, 0, Math.PI);
        ctx.strokeStyle = r.color;
        ctx.lineWidth = 2;
        ctx.stroke();

        const count = Math.round(8 + density * 10);
        for (let i = 0; i < count; i++) {
          const ang = (i / count) * Math.PI * 2 + t * r.speed;
          const x = cx + Math.cos(ang) * r.rx;
          const yy = y + Math.sin(ang) * r.ry;
          const front = Math.sin(ang) >= 0;
          const s = front ? 7 : 4.5;
          ctx.fillStyle = r.color;
          ctx.globalAlpha = (1 - zoomP) * (front ? 0.95 : 0.35);
          ctx.fillRect(x - s / 2, yy - s / 2, s, s);
        }
        ctx.globalAlpha = 1 - zoomP;
        ctx.fillStyle = '#120d09';
        ctx.strokeStyle = r.color;
        ctx.lineWidth = 1.6;
        ctx.beginPath();
        ctx.moveTo(cx, y + r.ry - 6);
        ctx.lineTo(cx + 6, y + r.ry);
        ctx.lineTo(cx, y + r.ry + 6);
        ctx.lineTo(cx - 6, y + r.ry);
        ctx.closePath();
        ctx.fill();
        ctx.stroke();

        ctx.save();
        ctx.font = '600 11px "IBM Plex Mono", monospace';
        ctx.fillStyle = r.color;
        ctx.textAlign = 'right';
        ctx.fillText(`${r.name} · ${r.us}`, cx - r.rx - 18, y + 4);
        ctx.restore();
      }
      ctx.restore();
    }

    if (zoomP > 0.02) {
      ctx.save();
      ctx.globalAlpha = zoomP;
      const padX = 52;
      const trackW = W - padX * 2;
      const prog = (t * 0.28) % 1;
      ctx.font = '600 11px "IBM Plex Mono", monospace';
      ctx.fillStyle = '#a99b88';
      ctx.fillText('SHARED 0 → 28 µs SWAP CLOCK (SLOW-MO CUTAWAY)', padX, 46);

      for (let i = 0; i <= 4; i++) {
        const tx = padX + (trackW * i) / 4;
        ctx.strokeStyle = 'rgba(241,230,210,0.12)';
        ctx.beginPath(); ctx.moveTo(tx, 64); ctx.lineTo(tx, H - 48); ctx.stroke();
        ctx.fillStyle = '#8b7e6d';
        ctx.fillText(`${i * 7} µs`, tx - 10, H - 28);
      }

      const lanes = [
        { label: 'tinyscript · swap + eval (3.38 µs)', frac: 3.38 / 28, color: '#f0db4f', y: 120 },
        { label: 'djs · wasm host swap (28.0 µs)', frac: 1.0, color: '#f2b891', y: 215 },
      ];
      for (const l of lanes) {
        ctx.fillStyle = l.color;
        ctx.fillText(l.label, padX, l.y - 14);
        ctx.fillStyle = 'rgba(241,230,210,0.06)';
        ctx.fillRect(padX, l.y, trackW, 30);
        const w = Math.min(prog, l.frac) * trackW;
        ctx.fillStyle = l.color;
        ctx.fillRect(padX, l.y, w, 30);
        const fx = padX + l.frac * trackW;
        ctx.strokeStyle = l.color;
        ctx.setLineDash([4, 3]);
        ctx.beginPath(); ctx.moveTo(fx, l.y - 6); ctx.lineTo(fx, l.y + 36); ctx.stroke();
        ctx.setLineDash([]);
      }
      const px = padX + prog * trackW;
      ctx.strokeStyle = '#7be3b0';
      ctx.lineWidth = 1.5;
      ctx.beginPath(); ctx.moveTo(px, 64); ctx.lineTo(px, H - 48); ctx.stroke();
      ctx.restore();
    }

    state.obeliskFrame = requestAnimationFrame(draw);
  };
  cancelAnimationFrame(state.obeliskFrame);
  state.obeliskFrame = requestAnimationFrame(draw);
}

function renderDepthPaper() {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--gem">Depth</span><span>components/components.css · .ta-paper-*, .ta-dof, .ta-gens</span></div>
      <h1>Paper levels, depth of field &amp; card generations</h1>
      <p>Interactive playground for the CSS depth utilities in <code>components/components.css</code>.</p>
    </div>

    <section class="sb-sec">
      <div class="sb-sec__head"><h2>1. Four paper elevation levels (.ta-paper-0..3)</h2><span>Depth from paper &amp; edge weight, not shadows</span></div>
      <div class="sb-paper-row">
        <div class="sb-paper-tile ta-paper-0" style="border:1px dashed var(--border-2)"><strong>Level 0 · Desk</strong><code style="font-size:11px;color:var(--fg-3)">.ta-paper-0</code></div>
        <div class="sb-paper-tile ta-paper-1"><strong>Level 1 · Sheet</strong><code style="font-size:11px;color:var(--fg-3)">.ta-paper-1</code></div>
        <div class="sb-paper-tile ta-paper-2"><strong>Level 2 · Vellum</strong><code style="font-size:11px;color:var(--fg-3)">.ta-paper-2</code></div>
        <div class="sb-paper-tile ta-paper-3"><strong>Level 3 · Loupe</strong><code style="font-size:11px;color:var(--fg-3)">.ta-paper-3</code></div>
      </div>
    </section>

    <section class="sb-sec">
      <div class="sb-sec__head"><h2>2. Focus &amp; depth of field (.ta-dof + .is-focus)</h2><span>Click any actor card to shift optical focus</span></div>
      <div class="sb-dof-grid ta-dof" id="sbDofDemo">
        <div class="sb-dof-actor"><b>order.401</b><span>running · paying</span></div>
        <div class="sb-dof-actor is-focus"><b>payment.88</b><span>waiting · stripe</span></div>
        <div class="sb-dof-actor"><b>cart.129</b><span>hibernated</span></div>
        <div class="sb-dof-actor"><b>mailer.03</b><span>done · sent</span></div>
      </div>
    </section>

    <section class="sb-sec">
      <div class="sb-sec__head"><h2>3. Stacked generations (.ta-gens)</h2><span>Hover to fan out earlier restarts / snapshots</span></div>
      <div style="max-width:340px;padding:18px 8px">
        <div class="ta-gens" style="--n:2">
          <div class="ta-gens__sheet" style="--i:2"></div>
          <div class="ta-gens__sheet" style="--i:1"></div>
          <div class="ta-gens__front ta-card">
            <span class="ta-gens__mark ta-gens__mark--tl"></span>
            <span class="ta-gens__mark ta-gens__mark--br"></span>
            <div class="ta-card__body" style="display:grid;gap:6px">
              <div style="display:flex;justify-content:space-between;align-items:center">
                <strong style="font:600 13.5px/1 var(--font-mono)">order.401</strong>
                <span class="ta-badge ta-badge--running" style="--c:var(--state-running);--b:var(--state-running-bg)"><span class="ta-badge__dot"></span>gen 2</span>
              </div>
              <p style="margin:0;font-size:13px;color:var(--fg-2)">Hover to inspect generations 0 and 1 stacked on registration offsets.</p>
            </div>
          </div>
        </div>
      </div>
    </section>
  </div>`;
}

function renderTokensColors() {
  const ramps = [
    {
      title: 'Core Drafting Ramp (Vellum, Graphite, Pine, Umber)',
      note: 'tokens/colors.css ↔ website/kit/design/tokens.xml',
      items: [
        ['--vellum-50', '#FAF6EE'], ['--vellum-100', '#F4EEE2'], ['--vellum-200', '#E7DECD'], ['--vellum-300', '#DACEB8'], ['--vellum-400', '#C9BAA0'],
        ['--graphite-500', '#766C60'], ['--graphite-600', '#5C544B'], ['--graphite-900', '#2A2622'],
        ['--pine-100', '#D8E8DF'], ['--pine-300', '#86C4AB'], ['--pine-400', '#5FAE8F'], ['--pine-500', '#1F5E4A'], ['--pine-600', '#194D3D'], ['--pine-900', '#12302A'],
        ['--umber-1000', '#120D09'], ['--umber-950', '#18120D'], ['--umber-900', '#201811'], ['--parchment-100', '#F1E6D2'],
      ],
    },
    {
      title: 'Field Guide Profile (tinyactors.dev)',
      note: 'tokens/profiles/field-guide.css · data-profile="field-guide"',
      items: [
        ['--field-paper', '#FAF6EA'], ['--field-soft', '#EFE7D5'], ['--field-ink', '#242D23'], ['--field-muted', '#505B4B'],
        ['--field-rule', '#CFC8B3'], ['--field-pine', '#194733'], ['--field-leaf', '#C5D294'], ['--field-plate', '#E5E8CE'],
        ['--field-inverse', '#F7F7E8'], ['--iso-pine-top', '#D3E2CC'], ['--iso-pine-left', '#A4BF9E'], ['--iso-pine-right', '#779E80'],
      ],
    },
    {
      title: 'TinyScript Profile (tinyscript.tinyactors.dev)',
      note: 'tokens/profiles/tinyscript.css · data-profile="tinyscript"',
      items: [
        ['--signal-yellow', '#F0DB4F'], ['--signal-ink', '#120D09'], ['--signal-sand', '#EFE7D8'], ['--signal-mint', '#7BE3B0'],
        ['--signal-peach', '#F2B891'], ['--status-implemented', '#1F6F50'], ['--status-partial', '#D9822B'], ['--status-planned', '#64748B'],
      ],
    },
    {
      title: 'Lifecycle & Data Series',
      note: 'Shared semantic status + chart colors',
      items: [
        ['--state-running', 'var(--state-running)'], ['--state-waiting', 'var(--state-waiting)'], ['--state-done', 'var(--state-done)'],
        ['--state-error', 'var(--state-error)'], ['--state-stopped', 'var(--state-stopped)'],
        ['--data-1', 'var(--data-1)'], ['--data-2', 'var(--data-2)'], ['--data-3', 'var(--data-3)'],
        ['--data-4', 'var(--data-4)'], ['--data-5', 'var(--data-5)'], ['--data-6', 'var(--data-6)'],
      ],
    },
  ];
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Profiles</span><span>tokens/colors.css + tokens/profiles/*.css</span></div>
      <h1>Colors &amp; three brand registers</h1>
      <p>Click any swatch to copy its CSS token. Core tokens stay locked 1:1 with <code>website/kit/design/tokens.xml</code>; Field Guide and TinyScript load as optional profile stylesheets.</p>
    </div>
    ${ramps.map((r) => `
      <section class="sb-sec">
        <div class="sb-sec__head"><h2>${esc(r.title)}</h2><span>${esc(r.note)}</span></div>
        <div class="sb-ramp">
          ${r.items.map(([name, val]) => `
            <button type="button" class="sb-swatch" data-copy="${esc(`var(${name})`)}">
              <span class="sb-swatch__chip" style="background:${esc(val)}"></span>
              <span class="sb-swatch__name">${esc(name)}</span>
              <span class="sb-swatch__val">${esc(val)}</span>
            </button>`).join('')}
        </div>
      </section>`).join('')}
  </div>`;
}

function renderTokensGradients() {
  const washes = [
    { cls: 'wash--signal-grid', title: 'Signal Yellow Drafting Grid', sub: '--signal-yellow + --signal-grid', desc: '40px hairline grid over #F0DB4F with crisp 2px ink rule.', css: 'tokens/profiles/tinyscript.css' },
    { cls: 'wash--umber-stage', title: 'Deep Umber Radial Stage', sub: '.ta-stage--dark', desc: 'Dual elliptical pine + signal washes over --stage-dark (#120D09) for 3D exhibits.', css: '--stage-glow-pine, --stage-glow-signal, --stage-dark' },
    { cls: 'wash--compare-hero', title: 'Compare Interference Wash', sub: 'tinyscript /compare/*', desc: 'Split radial wash pairing Signal Yellow (left) with competitor accent (right) over vellum.', css: 'radial-gradient(yellow) + radial-gradient(--compare-accent)' },
    { cls: 'wash--compare-ink', title: 'Dark Verdict Dot-Grid Band', sub: 'tinyscript /compare/* footer', desc: '24px subtle dot matrix layered under dual ambient radial glows on #140E0A.', css: 'dual radial accents + 24px 1px dot matrix' },
    { cls: 'wash--field-ochre', title: 'Field Guide Warm Ochre Glow', sub: '--field-hero-glow', desc: 'Gentle 18% ochre radial warmth rising out of --field-soft behind the live anthill.', css: 'tokens/profiles/field-guide.css' },
    { cls: 'wash--field-scrim', title: 'Field Guide Hero Scrim', sub: '--field-hero-scrim', desc: '90° left headline fade + 0° top/bottom feather keeping hero copy legible over the live WebGL2 anthill.', css: 'tokens/profiles/field-guide.css' },
    { cls: 'wash--field-pine', title: 'Field Guide Deep Pine Band', sub: '--field-pine + --field-leaf', desc: 'Full-bleed pine section (#194733) paired with --field-leaf (#C5D294) primary CTA buttons.', css: 'tokens/profiles/field-guide.css' },
    { cls: 'wash--dot-canvas', title: 'Interactive Simulator Dot Canvas', sub: '--bg-dots', desc: '15px dotted drafting surface for live statechart and multi-service zoom simulators.', css: 'tokens/effects.css (--bg-dots)' },
    { cls: 'wash--hatch-gap', title: 'Diagonal Unallocated Gap Hatch', sub: '--hatch-gap', desc: '135° hairline hatch marking unallocated memory gaps in Atlas and timeline gaps in the Inspector.', css: 'tokens/effects.css (--hatch-gap)' },
    { cls: 'wash--spotlight', title: 'Cursor-Tracked Card Spotlight', sub: '--spotlight-wash (move pointer!)', desc: 'Subtle 320px radial yellow glow following --mx / --my pointer coordinates on hover.', css: 'tokens/effects.css (--spotlight-wash)' },
    { cls: 'wash--mood-frost', title: 'Mood-Image Frosted Vellum Sheet', sub: '--mood-paper', desc: '30% mood image behind page with 72% translucent frosted paper (opaque on reduced-transparency).', css: 'tokens/effects.css (--mood-paper)', frost: true },
  ];
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Tokens</span><span>tokens/effects.css + tokens/profiles/*.css</span></div>
      <h1>Atmospheric washes &amp; surfaces</h1>
      <p>Reading surfaces stay flat paper. Interactive exhibits, heroes, and dark stages use these restrained, tokenized washes while preserving high text contrast and reduced-motion/transparency parity. For live WebGL and procedural canvas renderers, see <a href="#shaders">Shaders &amp; Procedural Surfaces</a>.</p>
    </div>
    <div class="sb-grid-3">
      ${washes.map((w) => `
        <article class="sb-wash-card">
          <div class="sb-wash-preview ${w.cls}" ${w.cls === 'wash--spotlight' ? 'data-sb-spotlight' : ''}>
            ${w.frost
              ? `<div class="wash-frost-sheet"><strong>${esc(w.title)}</strong><span>${esc(w.sub)}</span></div>`
              : `<strong>${esc(w.title)}</strong><span>${esc(w.sub)}</span>`}
          </div>
          <div class="sb-wash-meta">
            <p>${esc(w.desc)}</p>
            <code>${esc(w.css)}</code>
          </div>
        </article>`).join('')}
    </div>
  </div>`;
}

function renderTokensType() {
  const typeCards = state.catalog.guidelines.filter((g) => g.group === 'Type');
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--skill">Guidelines</span><span>Newsreader · IBM Plex Sans · IBM Plex Mono</span></div>
      <h1>Typography &amp; editorial rules</h1>
      <p>Newsreader carries display headlines (italic on the single emphasised word) and long-form prose; IBM Plex Sans carries UI and dense docs tables; IBM Plex Mono carries code, identifiers, and tabular numbers. No eyebrows above headings on web or docs pages.</p>
    </div>
    <div class="sb-demo-box">
      <div style="font:400 clamp(34px,4.5vw,56px)/1.02 var(--font-display);letter-spacing:-0.03em">Statecharts that run as a <em>library</em></div>
      <div style="font:var(--type-prose);max-width:60ch;color:var(--fg-2)">Every claim links to its source. Examples model real systems people build: orders, payments, subscriptions, checkouts, and chat rooms.</div>
    </div>
    ${typeCards.map((c) => renderIframeCard(c, 20)).join('')}
  </div>`;
}

function renderTokensRadii() {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Tokenized</span><span>tokens/spacing.css ↔ website/kit/design/tokens.xml</span></div>
      <h1>Intentional radii split: 2px plates vs 6px panels</h1>
      <p>Drafting plates, sheets, memory grids, code blocks, and buttons stay crisp (<code>--radius-1: 1px</code>, <code>--radius-2: 2px</code>). Editorial/reference cards, disclosure drawers, and dark stages use <code>--radius-panel: 6px</code>.</p>
    </div>
    <div class="sb-grid-2">
      <div class="sb-radius-sample" style="border-radius:var(--radius-2)">
        <div style="display:flex;justify-content:space-between;align-items:center">
          <strong>Drafting &amp; Controls (--radius-2: 2px)</strong>
          <span class="sb-pill sb-pill--skill">sheets · memory · buttons</span>
        </div>
        <p style="margin:0;font-size:13.5px;color:var(--fg-2)">Sharp architectural corners for sheets, instrument plates, memory cells, inputs, and action buttons.</p>
        <div style="display:flex;gap:8px;margin-top:6px">
          <button class="ta-btn ta-btn--primary ta-btn--sm">Primary</button>
          <span class="ta-tag">PAY.OK</span>
        </div>
      </div>
      <div class="sb-radius-sample" style="border-radius:var(--radius-panel)">
        <div style="display:flex;justify-content:space-between;align-items:center">
          <strong>Editorial Panels (--radius-panel: 6px)</strong>
          <span class="sb-pill sb-pill--new">cards · drawers · stages</span>
        </div>
        <p style="margin:0;font-size:13.5px;color:var(--fg-2)">Subtle corner softening for reference cards, wire disclosures, segmented trays, and dark stages; <code>--radius-pill</code> for switches and stacked meters.</p>
        <div style="display:flex;gap:8px;margin-top:6px;align-items:center">
          <span class="sb-seg"><button type="button" aria-pressed="true">Active</button><button type="button">Other</button></span>
          <span style="padding:3px 9px;border-radius:var(--radius-pill);font:500 11px/1 var(--font-mono);background:var(--state-running-bg);color:var(--state-running)">implemented</span>
        </div>
      </div>
    </div>
  </div>`;
}

function renderKitControls() {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Site Kit</span><span>website/kit/components/tabs.mjs · source-popover.mjs · glossary.mjs</span></div>
      <h1>Unified segmented selector &amp; native source popover</h1>
      <p>Production interactive primitives built in <code>website/kit/</code> and TinyScript for switching runtimes and inspecting source code without navigating away.</p>
    </div>

    <section class="sb-sec">
      <div class="sb-sec__head"><h2>1. Unified Segmented Selector (.ta-tabs--segmented / .ta-seg)</h2><span>Single row, high-contrast active state, 44px mobile target</span></div>
      <div class="sb-demo-box">
        <div class="sb-seg" role="tablist" id="kitSegDemo">
          <button type="button" role="tab" aria-selected="true" data-seg-panel="node">Node.js</button>
          <button type="button" role="tab" aria-selected="false" data-seg-panel="python">Python</button>
          <button type="button" role="tab" aria-selected="false" data-seg-panel="c11">C11</button>
          <button type="button" role="tab" aria-selected="false" data-seg-panel="wasm">WASM</button>
        </div>
        <div id="kitSegOutput" style="padding:12px 14px;background:var(--surface-code);border:1px solid var(--code-border);font:var(--type-code)">npm install @tinyactors/node</div>
      </div>
    </section>

    <section class="sb-sec">
      <div class="sb-sec__head"><h2>2. Native Popover Source Viewer (data-source-popover)</h2><span>Opens inline &lt;ta-source&gt; without leaving the page</span></div>
      <div class="sb-demo-box">
        <p style="margin:0;font-size:14.5px;line-height:1.6;color:var(--fg-2)">
          Every claim and benchmark links directly to its real source code. Click
          <button type="button" class="kit-source-trigger" id="kitSourceBtn">order_host.c</button>
          to inspect the file inline in a viewport-clamped popover.
        </p>
        <dialog class="kit-source-popover" id="kitSourcePop">
          <div class="kit-source-popover__head">
            <span>examples/embedding/order_host.c · C11</span>
            <button type="button" class="ta-btn ta-btn--ghost ta-btn--sm" id="kitSourceClose">×</button>
          </div>
          <pre><code>/* Fixed-budget host loop: zero malloc after init */
ta_host_t *host = ta_host_init(arena, arena_bytes, &amp;cfg);
ta_actor_id id = ta_host_spawn(host, &amp;order_chart);
ta_host_send(host, id, "PAY", payload);
ta_host_run(host);</code></pre>
        </dialog>
      </div>
    </section>
  </div>`;
}

function renderKitDisclosure() {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Site Kit</span><span>&lt;more summary&gt; &amp; .wire-grid</span></div>
      <h1>Progressive disclosure &amp; expandable wire cards</h1>
      <p>Keeps reference and protocol docs scannable while preserving deep detail. Clicking any 2-column wire card expands it full-width (<code>grid-column: 1 / -1</code>) in place.</p>
    </div>

    <section class="sb-sec">
      <div class="sb-sec__head"><h2>1. Progressive Disclosure (&lt;more summary="..."&gt;)</h2><span>website/kit/style/sections.css</span></div>
      <div class="sb-demo-box">
        <details class="kit-more">
          <summary>Show allocator alignment &amp; pool sizing rules</summary>
          <div class="kit-more__body">
            Every host arena is divided at init into fixed pools (actors, mailboxes, timers, blobs). After <code>ta_host_init</code> returns, the runtime performs zero heap allocations on the event hot path.
          </div>
        </details>
      </div>
    </section>

    <section class="sb-sec">
      <div class="sb-sec__head"><h2>2. Expandable 2-column Wire Grid (.wire-grid)</h2><span>Click any card to span full width</span></div>
      <div class="kit-wire-grid">
        <details class="kit-wire-card">
          <summary><span>Request Frame</span><span class="kit-wire-tag">tag 0x01 · array(4)</span></summary>
          <div class="kit-wire-body">[1, req_id: uint, method: tstr, params: any] — Engine-to-host or host-to-engine RPC frame encoded in deterministic CBOR.</div>
        </details>
        <details class="kit-wire-card">
          <summary><span>Response Frame</span><span class="kit-wire-tag">tag 0x02 · array(4)</span></summary>
          <div class="kit-wire-body">[2, req_id: uint, ok: bool, value_or_err: any] — Correlates 1:1 with the originating request ID.</div>
        </details>
        <details class="kit-wire-card">
          <summary><span>Notification</span><span class="kit-wire-tag">tag 0x03 · array(3)</span></summary>
          <div class="kit-wire-body">[3, topic: tstr, body: any] — Fire-and-forget host notification; produces no reply frame.</div>
        </details>
        <details class="kit-wire-card">
          <summary><span>Snapshot Blob</span><span class="kit-wire-tag">tag 0x04 · bstr</span></summary>
          <div class="kit-wire-body">Opaque versioned byte image for actor hibernation and live cross-host migration.</div>
        </details>
      </div>
    </section>
  </div>`;
}

function renderKitBoards() {
  const groups = [
    {
      id: 'P1', name: 'Core runtime & arenas',
      cards: [
        { id: 'P1-1', title: 'Fixed-block memory arenas', status: 'done' },
        { id: 'P1-2', title: 'SCXML macrostep loop', status: 'done' },
        { id: 'P1-3', title: 'Deterministic timer wheel', status: 'done' },
        { id: 'P1-4', title: 'Live migration blobs', status: 'running' },
        { id: 'P1-5', title: 'Cross-segment routing', status: 'done' },
        { id: 'P1-6', title: 'OTLP span streaming', status: 'waiting' },
      ],
    },
    {
      id: 'P2', name: 'Design system refresh',
      cards: [
        { id: 'P2-1', title: 'Sync tokens with tokens.xml', status: 'done' },
        { id: 'P2-2', title: 'Promote depth & 3D cards', status: 'done' },
        { id: 'P2-3', title: 'Add brand profile CSS', status: 'done' },
        { id: 'P2-4', title: 'Document Site Kit widgets', status: 'done' },
        { id: 'P2-5', title: 'Register Orb portal', status: 'running' },
        { id: 'P2-6', title: 'Vendor Icon.jsx SVGs', status: 'waiting' },
      ],
    },
  ];
  const colorOf = (s) => ({
    done: ['var(--state-done-bg)', 'var(--state-done)'],
    running: ['var(--state-running-bg)', 'var(--state-running)'],
    waiting: ['var(--state-waiting-bg)', 'var(--state-waiting)'],
    error: ['var(--state-error-bg)', 'var(--state-error)'],
  }[s] || ['var(--surface-2)', 'var(--fg-2)']);

  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Site Kit</span><span>website/kit/style/board.css &amp; components/board.mjs</span></div>
      <h1>Mosaic status board (.board)</h1>
      <p>Phase tiles start collapsed with a proportional status-square mosaic behind the title. Click any tile below to expand it into a full-width row of status-colored cards.</p>
    </div>
    <div class="kit-board-groups" id="kitBoardDemo">
      ${groups.map((g) => `
        <div class="kit-board-group" data-board-group>
          <div class="kit-board-mosaic">
            ${g.cards.concat(g.cards).slice(0, 12).map((c) => {
              const [cb, cf] = colorOf(c.status);
              return `<div class="kit-board-cell" style="--cb:${cb};--cf:${cf}"></div>`;
            }).join('')}
          </div>
          <div class="kit-board-head">
            <span style="font:500 11.5px/1 var(--font-mono);color:var(--fg-2)">${g.id}</span>
            <strong style="font:600 15px/1.25 var(--font-sans)">${g.name}</strong>
            <span style="font:500 11.5px/1 var(--font-mono);color:var(--fg-2)">${g.cards.length} items · click to toggle</span>
          </div>
          <div class="kit-board-cards">
            ${g.cards.map((c) => {
              const [cb, cf] = colorOf(c.status);
              return `<div class="kit-board-card" style="--cb:${cb};--cf:${cf}"><small>${c.id} · ${c.status}</small><span>${c.title}</span></div>`;
            }).join('')}
          </div>
        </div>`).join('')}
    </div>
  </div>`;
}

function renderKitBars() {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Site Kit</span><span>website/kit/style/bars.css + tinyscript/style/site.css</span></div>
      <h1>Ruled drafting bars &amp; stacked status bars</h1>
      <p>Quantities are drawn as ink-outlined bars on a track ruled every 20% between vertical end ticks (<code>bars.css</code>), paired with stacked conformance meters (<code>.ref-stack-bar</code>).</p>
    </div>
    <div class="sb-demo-box">
      <div style="display:flex;justify-content:space-between;align-items:center">
        <strong>Ruled comparison bars (20% drafting ticks)</strong>
        <button type="button" class="ta-btn ta-btn--secondary ta-btn--sm" id="kitReplayBars">Replay sweep</button>
      </div>
      <div class="kit-bars" id="kitBarsList">
        <div class="kit-bar-row"><span>tinyscript (C11)</span><div class="kit-bar-track"><div class="kit-bar-fill" style="width:14%"></div></div><span class="kit-bar-val">1.4 KiB</span></div>
        <div class="kit-bar-row"><span>djs (WASM)</span><div class="kit-bar-track"><div class="kit-bar-fill kit-bar-fill--alt" style="width:46%"></div></div><span class="kit-bar-val">11.2 KiB</span></div>
        <div class="kit-bar-row"><span>quickjs-wasi</span><div class="kit-bar-track"><div class="kit-bar-fill kit-bar-fill--done" style="width:88%"></div></div><span class="kit-bar-val">29.6 KiB</span></div>
      </div>
    </div>
    <div class="sb-demo-box">
      <strong>Stacked status meter (.ref-stack-bar)</strong>
      <div class="kit-stack-bar">
        <span style="width:74%;background:var(--status-implemented)" title="Implemented 74%"></span>
        <span style="width:12%;background:var(--status-partial)" title="Partial 12%"></span>
        <span style="width:9%;background:var(--status-planned)" title="Planned 9%"></span>
        <span style="width:5%;background:var(--status-excluded)" title="Excluded 5%"></span>
      </div>
      <div style="display:flex;flex-wrap:wrap;gap:14px;font:500 12px/1 var(--font-mono);color:var(--fg-2)">
        <span><strong style="color:var(--status-implemented)">74%</strong> implemented</span>
        <span><strong style="color:var(--status-partial)">12%</strong> partial</span>
        <span><strong style="color:var(--status-planned)">9%</strong> planned</span>
        <span><strong>5%</strong> excluded</span>
      </div>
    </div>
  </div>`;
}

function renderKitInstrument() {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--new">Site Kit</span><span>.ta-instrument + SVG Protocol Sequence Diagram</span></div>
      <h1>Instrument plate &amp; protocol sequence diagram</h1>
      <p>The shared <code>.ta-instrument</code> plate frames self-contained schematics with an inset hairline rule and construction grid. TinyScript adds token-colored SVG sequence diagrams for host/engine protocol flows.</p>
    </div>
    <div class="ta-instrument ta-instrument__grid" style="padding:22px">
      <svg viewBox="0 0 680 200" style="width:100%;height:auto;display:block" aria-label="Host to Engine protocol sequence diagram">
        <rect x="24" y="14" width="160" height="36" class="ta-schematic-node"/>
        <text x="104" y="37" text-anchor="middle" style="font:600 12px var(--font-mono);fill:var(--fg-1)">HOST PROCESS</text>
        <rect x="260" y="14" width="160" height="36" class="ta-schematic-node"/>
        <text x="340" y="37" text-anchor="middle" style="font:600 12px var(--font-mono);fill:var(--fg-1)">TINYACTORS CORE</text>
        <rect x="496" y="14" width="160" height="36" class="ta-schematic-node"/>
        <text x="576" y="37" text-anchor="middle" style="font:600 12px var(--font-mono);fill:var(--fg-1)">IO PROCESSOR</text>

        <line x1="104" y1="50" x2="104" y2="186" stroke="var(--border-2)" stroke-dasharray="4 4"/>
        <line x1="340" y1="50" x2="340" y2="186" stroke="var(--state-running)" stroke-opacity="0.5" stroke-dasharray="4 4"/>
        <line x1="576" y1="50" x2="576" y2="186" stroke="var(--state-waiting)" stroke-opacity="0.5" stroke-dasharray="4 4"/>

        <line x1="104" y1="86" x2="332" y2="86" stroke="var(--state-running)" stroke-width="1.8"/>
        <polygon points="340,86 330,81 330,91" fill="var(--state-running)"/>
        <text x="222" y="78" text-anchor="middle" style="font:500 11px var(--font-mono);fill:var(--state-running)">ta_host_send("PAY", cbor)</text>

        <line x1="340" y1="126" x2="568" y2="126" stroke="var(--state-waiting)" stroke-width="1.8"/>
        <polygon points="576,126 566,121 566,131" fill="var(--state-waiting)"/>
        <text x="458" y="118" text-anchor="middle" style="font:500 11px var(--font-mono);fill:var(--state-waiting)">EFFECT: SEND stripe.charge</text>

        <line x1="576" y1="164" x2="112" y2="164" stroke="var(--fg-2)" stroke-width="1.5" stroke-dasharray="4 3"/>
        <polygon points="104,164 114,159 114,169" fill="var(--fg-2)"/>
        <text x="340" y="156" text-anchor="middle" style="font:500 11px var(--font-mono);fill:var(--fg-2)">ta_host_effects_ack() · batch lifetime ends</text>
      </svg>
    </div>
  </div>`;
}

function renderSkillComponent(cardID) {
  const card = state.catalog.componentCards.find((c) => c.id === cardID);
  if (!card) return '<div class="sb-page"><p>Component card not found.</p></div>';
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--skill">Skill Component</span><span>${esc(card.relPath)}</span></div>
      <h1>${esc(card.name)}</h1>
      <p>${esc(card.subtitle)}</p>
    </div>
    ${renderIframeCard(card, 24)}
  </div>`;
}

function renderGuidelinesGroup(group) {
  const cards = state.catalog.guidelines.filter((g) => g.group.toLowerCase() === group);
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--skill">Guidelines</span><span>${cards.length} specimen cards</span></div>
      <h1>Guidelines · ${esc(group[0].toUpperCase() + group.slice(1))}</h1>
      <p>Live rendered specimen cards directly from <code>.agents/skills/tinyactors-design/guidelines/</code>, synced with the current Light/Dark theme.</p>
    </div>
    ${cards.map((c) => renderIframeCard(c, 22)).join('')}
  </div>`;
}

function renderFullEmbed(item, badge) {
  return `
  <div class="sb-page">
    <div class="sb-page-head">
      <div class="sb-page-head__meta"><span class="sb-pill sb-pill--skill">${esc(badge)}</span><span>${esc(item.relPath)}</span></div>
      <h1>${esc(item.name)}</h1>
      <p>${esc(item.subtitle)}</p>
    </div>
    <article class="sb-specimen">
      <div class="sb-specimen__bar">
        <div class="sb-specimen__title"><strong>${esc(item.name)}</strong></div>
        <div class="sb-specimen__actions"><a class="ta-btn ta-btn--ghost ta-btn--sm" href="${esc(cardURL(item.url))}" target="_blank" rel="noopener">Open full screen ↗</a></div>
      </div>
      <div class="sb-specimen__frame-wrap">
        <iframe data-ds-frame src="${esc(cardURL(item.url))}" style="height:760px" title="${esc(item.name)}"></iframe>
      </div>
    </article>
  </div>`;
}

function buildNavGroups() {
  const c = state.catalog;
  const groups = [...NAV_STATIC];
  groups.push({
    group: `Skill Components (${c.componentCards.length})`,
    items: c.componentCards.map((card) => ({
      id: `comp-${card.id}`,
      label: card.name,
      pill: card.isDepth ? ['gem', '3D'] : null,
    })),
  });
  groups.push({
    group: `Guidelines (${c.guidelines.length} Cards)`,
    items: ['Brand', 'Colors', 'Type', 'Spacing'].map((g) => ({
      id: `guide-${g.toLowerCase()}`,
      label: `${g} (${c.guidelines.filter((x) => x.group === g).length})`,
      pill: null,
    })),
  });
  groups.push({
    group: 'UI Kits & Explorations',
    items: [
      { id: 'kit-website', label: 'Website UI Kit', pill: ['skill', 'Kit'] },
      { id: 'kit-inspector', label: 'Inspector UI Kit', pill: ['skill', 'Kit'] },
      { id: 'exp-memory', label: 'Memory Sketches', pill: ['gem', 'Sketches'] },
    ],
  });
  return groups;
}

function renderSidebar() {
  const nav = document.getElementById('sbNav');
  const groups = buildNavGroups();
  nav.innerHTML = groups.map((g) => `
    <div class="sb-nav-group">
      <div class="sb-nav-group__head"><span>${esc(g.group)}</span></div>
      ${g.items.map((it) => `
        <a class="sb-nav-link ${state.route === it.id ? 'is-active' : ''}" href="#${esc(it.id)}">
          <span>${esc(it.label)}</span>
          ${it.pill ? `<span class="sb-pill sb-pill--${it.pill[0]}">${esc(it.pill[1])}</span>` : ''}
        </a>`).join('')}
    </div>`).join('');
}

function attachPageBehaviors() {
  document.querySelectorAll('[data-copy]').forEach((el) => {
    el.addEventListener('click', () => copyText(el.dataset.copy));
  });
  document.querySelectorAll('[data-sb-spotlight]').forEach((el) => {
    el.addEventListener('pointermove', (e) => {
      const r = el.getBoundingClientRect();
      el.style.setProperty('--mx', `${e.clientX - r.left}px`);
      el.style.setProperty('--my', `${e.clientY - r.top}px`);
    });
  });
  const dof = document.getElementById('sbDofDemo');
  if (dof) {
    dof.querySelectorAll('.sb-dof-actor').forEach((card) => {
      card.addEventListener('click', () => {
        dof.querySelectorAll('.sb-dof-actor').forEach((x) => x.classList.toggle('is-focus', x === card));
      });
    });
  }
  const seg = document.getElementById('kitSegDemo');
  const segOut = document.getElementById('kitSegOutput');
  if (seg && segOut) {
    const cmds = {
      node: 'npm install @tinyactors/node',
      python: 'uv add tinyactors',
      c11: 'cc -std=c11 main.c tinyactors.c -o app',
      wasm: 'npm install @tinyactors/wasm',
    };
    seg.querySelectorAll('[role="tab"]').forEach((btn) => {
      btn.addEventListener('click', () => {
        seg.querySelectorAll('[role="tab"]').forEach((b) => b.setAttribute('aria-selected', String(b === btn)));
        segOut.textContent = cmds[btn.dataset.segPanel] || '';
      });
    });
  }
  const srcBtn = document.getElementById('kitSourceBtn');
  const srcPop = document.getElementById('kitSourcePop');
  const srcClose = document.getElementById('kitSourceClose');
  if (srcBtn && srcPop) {
    srcBtn.addEventListener('click', () => srcPop.showModal());
    srcClose?.addEventListener('click', () => srcPop.close());
    srcPop.addEventListener('click', (e) => { if (e.target === srcPop) srcPop.close(); });
  }
  document.querySelectorAll('[data-board-group]').forEach((g) => {
    g.addEventListener('click', () => g.classList.toggle('is-open'));
  });
  const replay = document.getElementById('kitReplayBars');
  if (replay) {
    replay.addEventListener('click', () => {
      const fills = document.querySelectorAll('#kitBarsList .kit-bar-fill');
      fills.forEach((f) => { f.style.transition = 'none'; f.style.transform = 'scaleX(0)'; });
      requestAnimationFrame(() => requestAnimationFrame(() => {
        fills.forEach((f, i) => {
          f.style.transition = `transform 680ms cubic-bezier(0.16,1,0.3,1) ${i * 70}ms`;
          f.style.transform = 'scaleX(1)';
        });
      }));
    });
  }
  if (state.route === 'depth-obelisk') mountObeliskCanvas();
  if (state.route === 'shaders') {
    const fg = document.getElementById('shaderFieldGuide');
    const cmp = document.getElementById('shaderCompare');
    const amb = document.getElementById('shaderAmberGrid');
    if (fg) state.cleanups.push(mountFieldGuideAnthill(fg));
    if (cmp) state.cleanups.push(mountCompareInterferenceShader(cmp));
    if (amb) state.cleanups.push(mountAmberAntGrid(amb));
  }
}

function renderRoute() {
  cancelAnimationFrame(state.obeliskFrame);
  while (state.cleanups.length) {
    try { state.cleanups.pop()(); } catch {}
  }
  const main = document.getElementById('sbMain');
  const r = state.route;
  let html = '';
  if (r === 'overview') html = renderOverview();
  else if (r === 'shaders') html = renderShaders();
  else if (r === 'depth-exploded') html = renderDepthExploded();
  else if (r === 'depth-pcb') html = renderDepthPCB();
  else if (r === 'depth-sketches') html = renderDepthSketches();
  else if (r === 'depth-obelisk') html = renderDepthObelisk();
  else if (r === 'depth-paper') html = renderDepthPaper();
  else if (r === 'tokens-colors') html = renderTokensColors();
  else if (r === 'tokens-gradients') html = renderTokensGradients();
  else if (r === 'tokens-type') html = renderTokensType();
  else if (r === 'tokens-radii') html = renderTokensRadii();
  else if (r === 'kit-controls') html = renderKitControls();
  else if (r === 'kit-disclosure') html = renderKitDisclosure();
  else if (r === 'kit-boards') html = renderKitBoards();
  else if (r === 'kit-bars') html = renderKitBars();
  else if (r === 'kit-instrument') html = renderKitInstrument();
  else if (r.startsWith('comp-')) html = renderSkillComponent(r.slice(5));
  else if (r.startsWith('guide-')) html = renderGuidelinesGroup(r.slice(6));
  else if (r === 'kit-website') html = renderFullEmbed(state.catalog.uiKits[0], 'UI Kit');
  else if (r === 'kit-inspector') html = renderFullEmbed(state.catalog.uiKits[1], 'UI Kit');
  else if (r === 'exp-memory') html = renderFullEmbed(state.catalog.explorations[1], 'Exploration');
  else html = renderOverview();

  main.innerHTML = html;
  renderSidebar();
  attachPageBehaviors();
  document.getElementById('sbSidebar').classList.remove('is-open');
  window.scrollTo({ top: 0, behavior: 'instant' });
}

function setupSearch() {
  const dlg = document.getElementById('sbSearchDialog');
  const inp = document.getElementById('sbSearchInput');
  const out = document.getElementById('sbSearchResults');
  const openBtn = document.getElementById('sbSearchBtn');

  const index = () => buildNavGroups().flatMap((g) => g.items.map((it) => ({ ...it, group: g.group })));

  const renderResults = (q) => {
    const terms = q.trim().toLowerCase().split(/\s+/).filter(Boolean);
    const matches = index().filter((it) => {
      const hay = `${it.label} ${it.group} ${it.id}`.toLowerCase();
      return terms.every((t) => hay.includes(t));
    });
    out.innerHTML = matches.length
      ? matches.map((it) => `
        <a class="sb-search-item" href="#${esc(it.id)}" data-close-search>
          <div><strong>${esc(it.label)}</strong><small>${esc(it.group)}</small></div>
          ${it.pill ? `<span class="sb-pill sb-pill--${it.pill[0]}">${esc(it.pill[1])}</span>` : ''}
        </a>`).join('')
      : '<div style="padding:14px;color:var(--fg-3);font-size:13px">No matching components or tokens.</div>';
    out.querySelectorAll('[data-close-search]').forEach((a) => a.addEventListener('click', () => dlg.close()));
  };

  const open = () => {
    inp.value = '';
    renderResults('');
    dlg.showModal();
    inp.focus();
  };
  openBtn.addEventListener('click', open);
  inp.addEventListener('input', () => renderResults(inp.value));
  dlg.addEventListener('click', (e) => { if (e.target === dlg) dlg.close(); });
  window.addEventListener('keydown', (e) => {
    if ((e.key === '/' || ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k')) && !/INPUT|TEXTAREA/.test(document.activeElement?.tagName)) {
      e.preventDefault();
      open();
    }
  });
}

async function init() {
  const res = await fetch('/api/catalog.json');
  state.catalog = await res.json();

  document.getElementById('sbThemeBtn').addEventListener('click', () => {
    setTheme(state.theme === 'dark' ? 'light' : 'dark');
  });
  document.querySelectorAll('#sbProfileSeg button').forEach((btn) => {
    btn.addEventListener('click', () => setProfile(btn.dataset.profileSet));
  });
  document.getElementById('sbMenuBtn').addEventListener('click', () => {
    document.getElementById('sbSidebar').classList.toggle('is-open');
  });
  window.addEventListener('hashchange', () => {
    state.route = (location.hash || '#overview').slice(1) || 'overview';
    renderRoute();
  });

  setupSearch();
  renderRoute();
}

init();
