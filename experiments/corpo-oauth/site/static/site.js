// The site's few behaviours: the theme switch, a diagram's zoom and pan, and
// the filters of the chart and coverage lists. No framework, no build.
const root = document.documentElement;
const stored = (() => { try { return localStorage.getItem('theme'); } catch { return null; } })();
if (stored === 'light' || stored === 'dark') root.dataset.theme = stored;

const themeButton = document.getElementById('theme');
function showTheme() {
  const dark = root.dataset.theme ? root.dataset.theme === 'dark' : matchMedia('(prefers-color-scheme: dark)').matches;
  if (themeButton) { themeButton.textContent = dark ? '☀ Light' : '☾ Dark'; themeButton.setAttribute('aria-label', 'Switch to the ' + (dark ? 'light' : 'dark') + ' theme'); }
  return dark;
}
themeButton?.addEventListener('click', () => {
  const next = showTheme() ? 'light' : 'dark';
  root.dataset.theme = next;
  try { localStorage.setItem('theme', next); } catch { /* private window */ }
  showTheme();
});
showTheme();

// Diagram: fit, zoom in and out, drag to pan.
for (const box of document.querySelectorAll('[data-diagram]')) {
  const view = box.querySelector('.diagram-view'), image = view.querySelector('img');
  let scale = 1;
  const apply = () => {
    view.classList.toggle('fit', scale === 0);
    if (scale === 0) { image.style.width = ''; return; }
    image.style.width = (image.naturalWidth * scale) + 'px';
  };
  box.querySelector('[data-zoom="fit"]')?.addEventListener('click', () => { scale = 0; apply(); });
  box.querySelector('[data-zoom="in"]')?.addEventListener('click', () => { scale = (scale || fitScale()) * 1.25; apply(); });
  box.querySelector('[data-zoom="out"]')?.addEventListener('click', () => { scale = Math.max(0.1, (scale || fitScale()) / 1.25); apply(); });
  box.querySelector('[data-zoom="one"]')?.addEventListener('click', () => { scale = 1; apply(); });
  const fitScale = () => image.clientWidth / (image.naturalWidth || image.clientWidth || 1);
  // Natural size by default: a large chart fitted to the page is unreadable;
  // a chart narrower than the page is shown whole.
  image.addEventListener('load', apply);
  if (image.complete) apply();
  let drag = null;
  view.addEventListener('pointerdown', event => { drag = {x: event.clientX, y: event.clientY, left: view.scrollLeft, top: view.scrollTop}; view.setPointerCapture(event.pointerId); });
  view.addEventListener('pointermove', event => { if (!drag) return; view.scrollLeft = drag.left - (event.clientX - drag.x); view.scrollTop = drag.top - (event.clientY - drag.y); });
  view.addEventListener('pointerup', () => { drag = null; });
  view.addEventListener('pointercancel', () => { drag = null; });
}

// A list filter: <input data-filter="selector"> hides the items whose text does not match.
for (const input of document.querySelectorAll('[data-filter]')) {
  const items = [...document.querySelectorAll(input.dataset.filter)];
  const select = input.dataset.select ? document.querySelector(input.dataset.select) : null;
  const update = () => {
    const words = input.value.toLowerCase().split(/\s+/).filter(Boolean);
    const kind = select ? select.value : '';
    let shown = 0;
    for (const item of items) {
      const text = item.dataset.text || item.textContent.toLowerCase();
      const visible = words.every(word => text.includes(word)) && (!kind || (item.dataset.kind || '').split(' ').includes(kind));
      item.hidden = !visible;
      if (visible) shown++;
    }
    const count = document.querySelector(input.dataset.count || '#filter-count');
    if (count) count.textContent = shown + ' of ' + items.length;
  };
  input.addEventListener('input', update);
  select?.addEventListener('change', update);
  update();
}
