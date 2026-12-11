// Native Popover glossary definitions for kit sites, modeled on sxml.tinyactors.dev.
// Enhances explicit glossary links (a.glossary-trigger) and the first eligible
// prose mention of unambiguous technical terms on each page so readers see a
// tinyscript-specific definition in place without navigating away.

const POPOVER_ID = 'ta-glossary-popover';

// Terms that are unambiguous technical / domain terms safe for automatic
// first-mention enhancement. Common English words (case, site, summary, cell,
// host, image, shape, driver, fragment, preparation, representation, widening,
// workspace) still open popovers whenever linked explicitly via <link to="glossary">.
const AUTO_TERMS = [
  // Case-sensitive acronyms & proper technical identifiers
  { id: 'webassembly', match: 'WebAssembly', exact: true },
  { id: 'webassembly', match: 'WASM', exact: true },
  { id: 'wasi', match: 'WASI', exact: true },
  { id: 'cbor', match: 'CBOR', exact: true },
  { id: 'jit', match: 'JIT', exact: true },
  { id: 'aot', match: 'AOT', exact: true },
  { id: 'c11', match: 'C11', exact: true },
  { id: 'icu', match: 'ICU', exact: true },
  { id: 'ecma-402', match: 'ECMA-402', exact: true },
  { id: 'intl', match: 'Intl', exact: true },
  { id: 'temporal', match: 'Temporal', exact: true },
  { id: 'shadowrealm', match: 'ShadowRealm', exact: true },
  { id: 'redos', match: 'ReDoS', exact: true },
  { id: 'estree', match: 'ESTree', exact: true },
  { id: 'commonjs', match: 'CommonJS', exact: true },
  { id: 'ir', match: 'IR', exact: true },
  { id: 'v8', match: 'V8', exact: true },
  { id: 'gc', match: 'GC', exact: true },
  { id: 'annex-b', match: 'Annex B', exact: true },

  // Case-insensitive multi-word & unambiguous technical terms
  { id: 'erasable-typescript', match: 'erasable TypeScript', exact: false },
  { id: 'register-bytecode', match: 'register bytecode', exact: false },
  { id: 'session-variable', match: 'session variables', exact: false },
  { id: 'session-variable', match: 'session variable', exact: false },
  { id: 'linked-image', match: 'linked images', exact: false },
  { id: 'linked-image', match: 'linked image', exact: false },
  { id: 'dynamic-word', match: 'dynamic words', exact: false },
  { id: 'dynamic-word', match: 'dynamic word', exact: false },
  { id: 'strict-mode', match: 'strict-mode', exact: false },
  { id: 'strict-mode', match: 'strict mode', exact: false },
  { id: 'aot', match: 'ahead-of-time', exact: false },
  { id: 'aot', match: 'ahead of time', exact: false },
  { id: 'gc', match: 'garbage collection', exact: false },
  { id: 'gc', match: 'garbage-collect', exact: false },
  { id: 'freestanding', match: 'freestanding', exact: false },
  { id: 'hibernation', match: 'hibernation', exact: false },
  { id: 'hibernation', match: 'hibernating', exact: false },
  { id: 'hibernation', match: 'hibernated', exact: false },
  { id: 'hibernation', match: 'hibernates', exact: false },
  { id: 'hibernation', match: 'hibernate', exact: false },
  { id: 'statechart', match: 'statecharts', exact: false },
  { id: 'statechart', match: 'statechart', exact: false },
  { id: 'test262', match: 'test262', exact: false },
  { id: 'tzdata', match: 'tzdata', exact: false },
  { id: 'sandbox', match: 'sandboxes', exact: false },
  { id: 'sandbox', match: 'sandboxed', exact: false },
  { id: 'sandbox', match: 'sandbox', exact: false },
  { id: 'intrinsic', match: 'intrinsics', exact: false },
  { id: 'intrinsic', match: 'intrinsic', exact: false },
  { id: 'lowering', match: 'lowering', exact: false },
  { id: 'boxing', match: 'unboxing', exact: false },
  { id: 'boxing', match: 'boxing', exact: false },
  { id: 'realm', match: 'realms', exact: false },
  { id: 'realm', match: 'realm', exact: false },
  { id: 'fuel', match: 'fuel', exact: false },
];

const SKIP_ANCESTORS = [
  'h1', 'h2', 'h3', 'h4', 'h5', 'h6',
  'a', 'button', 'summary', 'dt',
  'pre', 'code', 'kbd', 'samp', 'script', 'style', 'svg',
  'nav', 'header', 'footer',
  '.hero', '.items__term',
  '.glossary', '.glossary-trigger', '.glossary-panel',
  '.source-trigger', '[data-source-popover]', '.source-popover',
  '.proof-card', '.chess-demo', 'ta-source', 'ta-search', 'ta-protocol-log',
  '.hero-cmd', '.conformance-card', '.progress', '.comparison',
  '.zine-conf-sub', '.claim__source', '.meta', '.breadcrumb',
].join(', ');

const PROSE_CONTAINERS = 'p, li, dd, td, blockquote, figcaption';

const scriptEl = document.currentScript
  || document.querySelector('script[data-glossary]');
const glossaryPath = scriptEl?.dataset.glossary || '/glossary/';
let termsPromise = null;

if (typeof HTMLElement.prototype.showPopover === 'function') {
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init, { once: true });
  } else {
    init();
  }
}

function normalizePath(path) {
  return path.endsWith('/') ? path : `${path}/`;
}

function parseGlossaryDocument(doc) {
  const map = new Map();
  for (const el of doc.querySelectorAll('.glossary__term[id]')) {
    const id = el.id;
    const dt = el.querySelector('dt');
    const dd = el.querySelector('dd');
    if (!id || !dt || !dd) continue;
    const name = dt.textContent.replace(/#\s*$/, '').trim();
    map.set(id, {
      id,
      name,
      html: dd.innerHTML.trim(),
      href: `${glossaryPath}#${id}`,
    });
  }
  return map;
}

function loadTerms() {
  if (termsPromise) return termsPromise;
  if (normalizePath(location.pathname) === normalizePath(glossaryPath)) {
    termsPromise = Promise.resolve(parseGlossaryDocument(document));
    return termsPromise;
  }
  termsPromise = fetch(glossaryPath, { credentials: 'same-origin' })
    .then((res) => (res.ok ? res.text() : ''))
    .then((html) => {
      if (!html) return new Map();
      const doc = new DOMParser().parseFromString(html, 'text/html');
      return parseGlossaryDocument(doc);
    })
    .catch(() => new Map());
  return termsPromise;
}

function escapeRegex(str) {
  return str.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

function buildPattern(termsMap) {
  const active = AUTO_TERMS.filter((entry) => termsMap.has(entry.id));
  if (!active.length) return null;
  const sorted = [...active].sort((a, b) => b.match.length - a.match.length);
  const exactMap = new Map();
  const ciMap = new Map();
  for (const entry of sorted) {
    if (entry.exact) exactMap.set(entry.match, entry.id);
    else ciMap.set(entry.match.toLowerCase(), entry.id);
  }
  const regex = new RegExp(
    `(?<![\\p{L}\\p{N}_])(?:${sorted.map((e) => escapeRegex(e.match)).join('|')})(?![\\p{L}\\p{N}_])`,
    'gui',
  );
  return {
    regex,
    resolve(matched) {
      if (exactMap.has(matched)) return exactMap.get(matched);
      return ciMap.get(matched.toLowerCase()) || null;
    },
  };
}

function makeTriggerButton(id, labelNode) {
  const btn = document.createElement('button');
  btn.type = 'button';
  btn.className = 'glossary-trigger';
  btn.dataset.glossaryTerm = id;
  btn.setAttribute('aria-haspopup', 'dialog');
  btn.setAttribute('aria-expanded', 'false');
  btn.setAttribute('aria-controls', POPOVER_ID);
  btn.append(labelNode);
  return btn;
}

function enhanceAutoTerms(termsMap, seen) {
  if (normalizePath(location.pathname) === normalizePath(glossaryPath)) return;
  const main = document.querySelector('main');
  if (!main) return;
  const matcher = buildPattern(termsMap);
  if (!matcher) return;

  const exactCodeTerms = new Map();
  for (const entry of AUTO_TERMS) {
    if (termsMap.has(entry.id) && entry.exact) {
      exactCodeTerms.set(entry.match, entry.id);
    }
  }

  for (const container of main.querySelectorAll(PROSE_CONTAINERS)) {
    if (container.closest(SKIP_ANCESTORS)) continue;

    // 1. Enhance standalone inline <code> matching an exact technical identifier
    //    (such as <code>Temporal</code> or <code>Intl</code> in prose).
    for (const code of [...container.querySelectorAll('code')]) {
      if (code.closest('pre, a, button, .glossary-trigger, .claim__source')) continue;
      const text = code.textContent.trim();
      const id = exactCodeTerms.get(text);
      if (!id || seen.has(id)) continue;
      seen.add(id);
      const btn = makeTriggerButton(id, code.cloneNode(true));
      code.replaceWith(btn);
    }

    // 2. Enhance first eligible mention of each glossary term in prose text nodes.
    const walker = document.createTreeWalker(container, NodeFilter.SHOW_TEXT);
    const textNodes = [];
    let current = walker.nextNode();
    while (current) {
      if (current.nodeValue && current.nodeValue.trim().length > 1) {
        const parent = current.parentElement;
        if (parent && !parent.closest(SKIP_ANCESTORS)) {
          textNodes.push(current);
        }
      }
      current = walker.nextNode();
    }

    for (const textNode of textNodes) {
      const value = textNode.nodeValue;
      matcher.regex.lastIndex = 0;
      const frag = document.createDocumentFragment();
      let offset = 0;
      let changed = false;

      for (const match of value.matchAll(matcher.regex)) {
        const label = match[0];
        const id = matcher.resolve(label);
        if (!id || seen.has(id)) continue;
        seen.add(id);
        changed = true;
        if (match.index > offset) {
          frag.append(document.createTextNode(value.slice(offset, match.index)));
        }
        frag.append(makeTriggerButton(id, document.createTextNode(label)));
        offset = match.index + label.length;
      }

      if (changed) {
        if (offset < value.length) {
          frag.append(document.createTextNode(value.slice(offset)));
        }
        textNode.replaceWith(frag);
      }
    }
  }
}

function createPopover() {
  const panel = document.createElement('div');
  panel.id = POPOVER_ID;
  panel.className = 'glossary-panel';
  panel.setAttribute('popover', 'auto');
  panel.setAttribute('role', 'dialog');
  panel.setAttribute('aria-labelledby', `${POPOVER_ID}-title`);
  panel.innerHTML = [
    '<div class="glossary-panel__head">',
    `  <strong class="glossary-panel__title" id="${POPOVER_ID}-title"></strong>`,
    '  <button type="button" class="glossary-panel__close" aria-label="Close definition">×</button>',
    '</div>',
    '<div class="glossary-panel__body"></div>',
    '<div class="glossary-panel__foot">',
    '  <a class="glossary-panel__link" href="">Open in glossary <span aria-hidden="true">→</span></a>',
    '</div>',
  ].join('');
  document.body.append(panel);
  return panel;
}

function positionPanel(panel, anchorEl) {
  if (!anchorEl || !panel.matches(':popover-open')) return;
  const anchor = anchorEl.getBoundingClientRect();
  const { width, height } = panel.getBoundingClientRect();
  const gutter = 12;
  const gap = 8;
  const below = anchor.bottom + gap;
  const targetTop = below + height > window.innerHeight - gutter
    ? anchor.top - gap - height
    : below;
  const left = Math.max(gutter, Math.min(anchor.left, window.innerWidth - width - gutter));
  const top = Math.max(gutter, Math.min(targetTop, window.innerHeight - height - gutter));
  panel.style.left = `${left}px`;
  panel.style.top = `${top}px`;
}

async function init() {
  const termsMap = await loadTerms();
  if (!termsMap.size) return;

  const seen = new Set();
  for (const link of document.querySelectorAll('a.glossary-trigger[data-glossary-term]')) {
    const id = link.dataset.glossaryTerm;
    if (!termsMap.has(id)) continue;
    seen.add(id);
    link.setAttribute('aria-haspopup', 'dialog');
    link.setAttribute('aria-expanded', 'false');
    link.setAttribute('aria-controls', POPOVER_ID);
  }

  enhanceAutoTerms(termsMap, seen);

  const panel = createPopover();
  const titleEl = panel.querySelector('.glossary-panel__title');
  const bodyEl = panel.querySelector('.glossary-panel__body');
  const linkEl = panel.querySelector('.glossary-panel__link');
  const closeBtn = panel.querySelector('.glossary-panel__close');

  let activeTrigger = null;

  function setExpanded(trigger, expanded) {
    if (trigger) trigger.setAttribute('aria-expanded', String(expanded));
  }

  function renderTerm(term) {
    titleEl.textContent = term.name;
    bodyEl.innerHTML = term.html;
    linkEl.href = term.href;
  }

  function openFor(trigger, termID) {
    const term = termsMap.get(termID);
    if (!term) return;

    if (panel.matches(':popover-open') && activeTrigger === trigger && titleEl.textContent === term.name) {
      panel.hidePopover();
      return;
    }

    setExpanded(activeTrigger, false);
    activeTrigger = trigger;
    renderTerm(term);

    if (!panel.matches(':popover-open')) {
      panel.showPopover();
    }
    setExpanded(activeTrigger, true);
    positionPanel(panel, activeTrigger);
  }

  const reposition = () => positionPanel(panel, activeTrigger);

  panel.addEventListener('toggle', (event) => {
    if (event.newState === 'open') {
      window.addEventListener('resize', reposition);
      window.addEventListener('scroll', reposition, true);
    } else {
      window.removeEventListener('resize', reposition);
      window.removeEventListener('scroll', reposition, true);
      setExpanded(activeTrigger, false);
      activeTrigger = null;
    }
  });

  closeBtn.addEventListener('click', () => {
    if (panel.matches(':popover-open')) panel.hidePopover();
  });

  linkEl.addEventListener('click', () => {
    if (panel.matches(':popover-open')) panel.hidePopover();
  });

  // Cross-links inside a definition update the popover in-place without navigation.
  bodyEl.addEventListener('click', (event) => {
    const link = event.target.closest('a[data-glossary-term], a[href*="#"]');
    if (!link || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    const termID = link.dataset.glossaryTerm
      || (link.getAttribute('href')?.startsWith(`${glossaryPath}#`)
        ? link.getAttribute('href').slice(glossaryPath.length + 1)
        : null);
    if (!termID || !termsMap.has(termID)) return;
    event.preventDefault();
    renderTerm(termsMap.get(termID));
    positionPanel(panel, activeTrigger);
  });

  document.addEventListener('click', (event) => {
    if (event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    const trigger = event.target.closest('.glossary-trigger[data-glossary-term]');
    if (!trigger || panel.contains(trigger)) return;
    const id = trigger.dataset.glossaryTerm;
    if (!termsMap.has(id)) return;
    event.preventDefault();
    openFor(trigger, id);
  });
}
