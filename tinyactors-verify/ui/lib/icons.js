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

// The icon for a state that names none (v:icon), from words in its id.
const STATE_WORDS = [
  [/fail|error|broken|refus|reject/i, 'circle-x'],
  [/done|final|publish(ed)?$|live|success|ok$/i, 'circle-check'],
  [/idle|ready|steady|sampling|keeping/i, 'circle-dot'],
  [/wait|pending|press|queue/i, 'hourglass'],
  [/upload|push|send/i, 'upload'],
  [/charg|pay|card/i, 'credit-card'],
  [/open|brows/i, 'circle-dot'],
  [/build|render/i, 'hammer'],
  [/sign|auth|login|token/i, 'key-round'],
  [/retry|refresh/i, 'refresh-cw'],
  [/down|off/i, 'wifi-off'],
  [/^up$/i, 'wifi'],
];
export function stateIcon(node) {
  const named = node.element?.getAttributeNS?.('https://tinyactors.dev/ns/verify', 'icon');
  if (named) return named;
  if (node.kind === 'final') return 'flag';
  if (node.kind === 'parallel') return 'columns-2';
  for (const [re, icon] of STATE_WORDS) if (re.test(node.id ?? '')) return icon;
  return node.children?.length ? 'circle-dashed' : 'circle';
}
