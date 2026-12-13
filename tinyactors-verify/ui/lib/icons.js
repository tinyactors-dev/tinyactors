// Lucide icons (lucide-static), by name, as SVG text. Each file is fetched
// once through the import map ("lucide-static/icons/").
const cache = new Map();

export function iconSVG(name) {
  if (!name) return Promise.resolve('');
  if (!cache.has(name)) {
    const url = import.meta.resolve(`lucide-static/icons/${name}.svg`);
    // a name lucide does not have (brand icons left it in 1.0) shows a plain dot
    cache.set(name, fetch(url).then((r) => (r.ok ? r.text() : name === 'circle-dot' ? '' : iconSVG('circle-dot'))).then((t) => t.replace(/<!--.*?-->/s, '').trim()).catch(() => ''));
  }
  return cache.get(name);
}
