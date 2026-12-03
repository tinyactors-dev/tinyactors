async function asset(name, format = 'json') {
  const response = await fetch(new URL(name, import.meta.url));
  if (!response.ok) throw new Error('Could not load ' + name);
  return response[format]();
}

const styles = new Map();
function style(url) {
  if (!styles.has(url)) {
    const link = document.createElement('link');
    link.rel = 'stylesheet';
    link.href = new URL(url, import.meta.url);
    const loaded = new Promise((resolve, reject) => {
      link.onload = resolve;
      link.onerror = () => {
        styles.delete(url);
        link.remove();
        reject(new Error('Could not load ' + url));
      };
    });
    styles.set(url, loaded);
    document.head.append(link);
  }
  return styles.get(url);
}

const chartStyle = () => style('/vendor/scxmljs/dist/themes/tinyactors.css');

function plate(name) {
  const wrapper = document.createElement('div');
  wrapper.className = 'homepage-motion ta-instrument field-guide-motion--' + name;
  return wrapper;
}

async function anthillModule() {
  const response = await fetch('/vendor/tinyactors-wasm/tinyactors.wasm');
  if (!response.ok) throw new Error('Could not load the anthill runtime');
  if (response.headers.get('content-type') === 'application/wasm' && WebAssembly.compileStreaming) {
    return WebAssembly.compileStreaming(response);
  }
  return WebAssembly.compile(await response.arrayBuffer());
}

async function anthillSprites() {
  const image = new Image();
  image.src = new URL('./ant-atlas.webp', import.meta.url);
  try { await image.decode(); return image; }
  catch { return undefined; }
}

const start = document.querySelector('[data-start-anthill]');
async function startAnthill() {
  if (start.hasAttribute('aria-busy')) return;
  start.setAttribute('aria-busy', 'true');
  start.textContent = 'Loading the live anthill…';

  const wrapper = plate('ant');
  const backdrop = document.createElement('div');
  backdrop.className = 'field-guide-anthill-backdrop';
  backdrop.setAttribute('aria-hidden', 'true');
  const cover = start.closest('.hero__exhibit-cover');
  const fail = (error) => {
    console.warn('Homepage anthill:', error);
    backdrop.remove();
    wrapper.hidden = true;
    cover.hidden = false;
    start.removeAttribute('aria-busy');
    start.dataset.failed = '';
    start.textContent = 'Open the full anthill';
  };
  try {
    const [{ mount }, compiledModule, bakedSprites] = await Promise.all([
      import('/examples/anthill/page.mjs'), anthillModule(), anthillSprites(), chartStyle(),
    ]);
    document.querySelector('.hero').prepend(backdrop);
    cover.after(wrapper);
    await mount(wrapper, {
      compact: true, fixedPopulation: 20, initialRest: 0,
      followOffset: 0, followZoom: 9, stageTarget: backdrop,
      compiledModule, bakedSprites,
      onError: fail,
      onFollow() {
        if (cover.hidden || start.dataset.failed !== undefined) return;
        wrapper.dataset.ready = '';
        backdrop.dataset.ready = '';
        if (document.activeElement === start) {
          wrapper.querySelector('.anthill__follow button')?.focus({ preventScroll: true });
        }
        cover.hidden = true;
      },
    });
  } catch (error) { fail(error); }
}
start.addEventListener('click', (event) => {
  if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey || start.dataset.failed !== undefined) return;
  event.preventDefault();
  startAnthill();
});

const nearHero = new IntersectionObserver(([entry]) => {
  if (!entry.isIntersecting) return;
  nearHero.disconnect();
  // Let the page present its own content before fetching the simulation.
  const afterPaint = async () => {
    await document.fonts.ready;
    requestAnimationFrame(() => {
      if ('requestIdleCallback' in window) requestIdleCallback(startAnthill, { timeout: 500 });
      else setTimeout(startAnthill);
    });
  };
  if (document.readyState === 'complete') afterPaint();
  else addEventListener('load', afterPaint, { once: true });
}, { rootMargin: '120px' });
nearHero.observe(start.closest('.hero__exhibit'));

function exhibit(name, selector, position, title, load, controlsAbove = false) {
  const anchor = document.querySelector(selector);
  const marker = document.createElement('div');
  marker.setAttribute('aria-hidden', 'true');
  marker.className = 'homepage-motion-anchor';
  anchor.insertAdjacentElement(position, marker);
  const near = new IntersectionObserver(async ([entry]) => {
    if (!entry.isIntersecting) return;
    near.disconnect();
    try {
      const [[scene, options], { controls }] = await Promise.all([
        load(), import('./playback.mjs'), style('./scenes.css'), style('./playback.css'),
      ]);
      const wrapper = plate(name);
      marker.replaceWith(wrapper);
      try {
        const player = scene(wrapper, options);
        controls(wrapper, title, player, { controlsAbove });
        wrapper.dataset.ready = '';
      } catch (error) {
        wrapper.remove();
        throw error;
      }
    } catch (error) { console.warn('Homepage exhibit:', title, error); }
  }, { rootMargin: '120px' });
  near.observe(marker);
}

let connection;
function chart() {
  return connection ??= asset('connection.scxml', 'text').catch(error => {
    connection = undefined;
    throw error;
  });
}

exhibit('reconnect', '#use-cases .features', 'afterend', 'WebSocket reconnect', async () => {
  const [{ reconnectScene }, trace, chartText] = await Promise.all([
    import('./scenes.mjs'), asset('capture.json'), chart(), chartStyle(), style('./reconnect-visuals.css'),
  ]);
  return [reconnectScene, { trace, chartText, seconds: 15 }];
}, true);
exhibit('capacity', '#capacity .section__body', 'beforeend', 'Actors in one process', async () => {
  const [{ capacityScene }, benchmark, introChart] = await Promise.all([
    import('./capacity.mjs'), asset('websocket-capacity.json'), chart(), chartStyle(), style('./capacity-visuals.css'),
  ]);
  return [capacityScene, {
    seconds: 36, openingSeconds: 13, fillSeconds: 9, drafting: true, introChart,
    memoryBenchmark: { ...benchmark, href: new URL('websocket-capacity.json', import.meta.url) },
  }];
});
exhibit('property', '#simulation .section__body', 'afterend', 'Property testing', async () => {
  const [{ propertyScene }, recording] = await Promise.all([
    import('./property.mjs'), asset('property-capture.json'), style('./property-visuals.css'),
  ]);
  return [propertyScene, {
    recording, seconds: 21, bookmarks: true, explainWindow: true,
    rule: 'Each disconnect starts a new 30-second retry window',
  }];
});
exhibit('deploy', '#updates .prose', 'afterend', 'Deploy application logic', async () => {
  const { deploymentScene } = await import('./deployment.mjs');
  return [deploymentScene];
});
