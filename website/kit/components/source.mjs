// <ta-source>: reusable syntax-highlighted source code viewer for the site kit.
// Supports single-file and multi-file views (with accessible tab switching,
// keyboard navigation, optional line numbers, copy button, external links, and
// lazy URL fetching). Works declaratively via child <script type="text/plain">
// or <pre> elements, or imperatively via element.setFiles(files, options).

const COPY_SHOWN_MS = 1500;

const EXT_LANGUAGES = {
  js: 'javascript',
  mjs: 'javascript',
  cjs: 'javascript',
  jsx: 'javascript',
  ts: 'typescript',
  mts: 'typescript',
  cts: 'typescript',
  tsx: 'typescript',
  c: 'c',
  h: 'c',
  xml: 'xml',
  scxml: 'xml',
  xsl: 'xml',
  xslt: 'xml',
  xsd: 'xml',
  svg: 'xml',
  html: 'xml',
  json: 'json',
  jsonl: 'json',
  sh: 'shell',
  bash: 'shell',
  zsh: 'shell',
  py: 'python',
  yaml: 'yaml',
  yml: 'yaml',
  toml: 'toml',
  ini: 'ini',
  md: 'markdown',
};

const DISPLAY_LANGUAGES = {
  javascript: 'js',
  typescript: 'ts',
  python: 'py',
  markdown: 'md',
  shell: 'sh',
  bash: 'sh',
  xml: 'xml',
  scxml: 'scxml',
  json: 'json',
  c: 'c',
  yaml: 'yaml',
  toml: 'toml',
  ini: 'ini',
};

/** Infers a language name from a filename extension (or null when unknown). */
export function inferLanguage(filename = '') {
  const match = String(filename ?? '').trim().toLowerCase().match(/\.([a-z0-9]+)$/);
  return match ? (EXT_LANGUAGES[match[1]] ?? null) : null;
}

/** Normalizes file entries into a consistent shape for <ta-source>. */
export function normalizeFiles(files = []) {
  return [...files]
    .filter((entry) => entry && typeof entry === 'object')
    .map((entry, index) => {
      const name = String(entry.name ?? entry.file ?? `file-${index + 1}`).trim() || `file-${index + 1}`;
      const language = entry.language ? String(entry.language).trim().toLowerCase() : (inferLanguage(name) ?? 'text');
      const startLine = Number.isFinite(Number(entry.startLine)) && Number(entry.startLine) > 0
        ? Math.floor(Number(entry.startLine))
        : 1;
      return {
        name,
        language,
        code: typeof entry.code === 'string' ? entry.code : null,
        src: entry.src ? String(entry.src) : null,
        note: entry.note ? String(entry.note) : '',
        href: entry.href ? String(entry.href) : '',
        hrefLabel: entry.hrefLabel ? String(entry.hrefLabel) : '',
        startLine,
      };
    });
}

/**
 * Splits highlight.js HTML into per-line fragments while balancing open <span>
 * tags across line breaks (so multi-line comments and template literals stay
 * properly styled when rendered inside per-line wrappers).
 */
export function splitHighlightedLines(html) {
  const source = String(html ?? '').replace(/\n$/, '');
  const rawLines = source.split('\n');
  const openTags = [];
  const tagPattern = /<\/?span\b[^>]*>/g;
  return rawLines.map((line) => {
    const prefix = openTags.join('');
    let match;
    tagPattern.lastIndex = 0;
    while ((match = tagPattern.exec(line)) !== null) {
      if (match[0].startsWith('</')) openTags.pop();
      else openTags.push(match[0]);
    }
    const suffix = '</span>'.repeat(openTags.length);
    return prefix + line + suffix;
  });
}

function escapeHTML(text) {
  return String(text ?? '')
    .replaceAll('&', '&amp;')
    .replaceAll('<', '&lt;')
    .replaceAll('>', '&gt;');
}

function createSVGIcon(kind) {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('width', '14');
  svg.setAttribute('height', '14');
  svg.setAttribute('fill', 'none');
  svg.setAttribute('stroke', 'currentColor');
  svg.setAttribute('stroke-width', '2');
  svg.setAttribute('stroke-linecap', 'round');
  svg.setAttribute('stroke-linejoin', 'round');
  svg.setAttribute('aria-hidden', 'true');
  svg.classList.add('ta-source__icon', `ta-source__icon--${kind}`);
  if (kind === 'copy') {
    const rect = document.createElementNS(ns, 'rect');
    rect.setAttribute('x', '9');
    rect.setAttribute('y', '9');
    rect.setAttribute('width', '13');
    rect.setAttribute('height', '13');
    rect.setAttribute('rx', '2');
    const path = document.createElementNS(ns, 'path');
    path.setAttribute('d', 'M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1');
    svg.append(rect, path);
  } else {
    const poly = document.createElementNS(ns, 'polyline');
    poly.setAttribute('points', '20 6 9 17 4 12');
    svg.append(poly);
  }
  return svg;
}

let highlighterPromise = null;
function loadHighlighter() {
  if (!highlighterPromise) {
    highlighterPromise = import('./highlight.mjs').catch(() => null);
  }
  return highlighterPromise;
}

const fetchedCache = new Map();
function fetchSource(url) {
  if (!fetchedCache.has(url)) {
    const request = fetch(url).then((response) => {
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      return response.text();
    });
    request.catch(() => fetchedCache.delete(url));
    fetchedCache.set(url, request);
  }
  return fetchedCache.get(url);
}

async function writeClipboard(text) {
  try {
    await navigator.clipboard.writeText(text);
    return true;
  } catch {
    const area = Object.assign(document.createElement('textarea'), { value: text, readOnly: true });
    area.style.cssText = 'position:fixed;top:0;left:0;opacity:0';
    document.body.append(area);
    area.select();
    try {
      return document.execCommand('copy');
    } catch {
      return false;
    } finally {
      area.remove();
    }
  }
}

let instanceCounter = 0;

class SourceElement extends HTMLElement {
  constructor() {
    super();
    this._id = `ta-src-${++instanceCounter}`;
    this._files = [];
    this._activeIndex = 0;
    this._showLines = false;
    this._renderSeq = 0;
    this._copyTimer = null;
    this._initialized = false;
  }

  connectedCallback() {
    if (this._initialized) return;
    this._initialized = true;
    this._showLines = this.hasAttribute('lines');
    const maxHeight = this.getAttribute('max-height');
    if (maxHeight) this.style.setProperty('--ta-source-max-height', maxHeight);

    if (this._files.length === 0) {
      const parsed = this._readDeclarativeFiles();
      if (parsed.length > 0) {
        this._files = parsed;
        this._activeIndex = this._resolveIndex(this.getAttribute('active'));
      }
    }
    this._render();
  }

  get files() {
    return this._files;
  }

  set files(list) {
    this.setFiles(list);
  }

  get activeFile() {
    return this._files[this._activeIndex] ?? null;
  }

  setFiles(list, options = {}) {
    this._files = normalizeFiles(list);
    if (typeof options.lines === 'boolean') this._showLines = options.lines;
    else if (this.hasAttribute('lines')) this._showLines = true;
    if (options.maxHeight) this.style.setProperty('--ta-source-max-height', options.maxHeight);
    if (options.label) this.setAttribute('label', options.label);
    const requested = options.active !== undefined ? options.active : this.getAttribute('active');
    this._activeIndex = this._resolveIndex(requested);
    this._initialized = true;
    this._render();
  }

  select(target, focusTab = false) {
    const next = this._resolveIndex(target);
    if (next === this._activeIndex && this._panel) return;
    this._activeIndex = next;
    this._updateActiveState(focusTab);
    this.dispatchEvent(new CustomEvent('ta-source-change', {
      bubbles: true,
      detail: { index: this._activeIndex, file: this.activeFile },
    }));
  }

  _resolveIndex(target) {
    if (this._files.length === 0) return 0;
    if (typeof target === 'number' && Number.isInteger(target)) {
      return Math.max(0, Math.min(this._files.length - 1, target));
    }
    if (typeof target === 'string' && target.trim() !== '') {
      const byName = this._files.findIndex((f) => f.name === target);
      if (byName >= 0) return byName;
      const numeric = Number(target);
      if (Number.isInteger(numeric) && numeric >= 0 && numeric < this._files.length) return numeric;
    }
    return 0;
  }

  _readDeclarativeFiles() {
    const sources = [];
    for (const child of [...this.children]) {
      if (child.tagName === 'SCRIPT' && child.type === 'text/plain') {
        sources.push({
          name: child.dataset.file || child.getAttribute('title') || '',
          language: child.dataset.language || '',
          code: child.dataset.src ? null : child.textContent.replace(/^\n/, ''),
          src: child.dataset.src || null,
          note: child.dataset.note || '',
          href: child.dataset.href || '',
          hrefLabel: child.dataset.hrefLabel || '',
          startLine: child.dataset.startLine || 1,
        });
      } else if (child.tagName === 'PRE') {
        const codeNode = child.querySelector('code');
        sources.push({
          name: child.dataset.file || codeNode?.dataset.file || '',
          language: child.dataset.language || codeNode?.dataset.language || '',
          code: child.dataset.src ? null : (codeNode ?? child).textContent,
          src: child.dataset.src || null,
          note: child.dataset.note || '',
          href: child.dataset.href || '',
          hrefLabel: child.dataset.hrefLabel || '',
          startLine: child.dataset.startLine || 1,
        });
      }
    }
    return normalizeFiles(sources);
  }

  _render() {
    this.classList.add('ta-code', 'ta-source');
    this.classList.toggle('ta-source--lines', this._showLines);

    if (this._files.length === 0) {
      this.replaceChildren();
      this._panel = null;
      return;
    }

    const head = document.createElement('div');
    head.className = 'ta-code__head ta-source__head';

    this._tabs = [];
    if (this._files.length > 1) {
      const tablist = document.createElement('div');
      tablist.className = 'ta-tabs ta-tabs--segmented ta-source__tabs';
      tablist.setAttribute('role', 'tablist');
      tablist.setAttribute('aria-label', this.getAttribute('label') || 'Source files');

      this._files.forEach((file, index) => {
        const tab = document.createElement('button');
        tab.type = 'button';
        tab.role = 'tab';
        tab.className = 'ta-tab ta-source__tab';
        tab.id = `${this._id}-tab-${index}`;
        tab.setAttribute('aria-controls', `${this._id}-panel`);
        tab.textContent = file.name;
        tab.addEventListener('click', () => this.select(index));
        tab.addEventListener('keydown', (event) => this._onTabKeydown(event, index));
        tablist.append(tab);
        this._tabs.push(tab);
      });
      head.append(tablist);
    } else {
      const title = document.createElement('span');
      title.className = 'ta-source__filename';
      title.textContent = this._files[0].name;
      head.append(title);
    }

    const actions = document.createElement('div');
    actions.className = 'ta-source__actions';

    this._meta = document.createElement('span');
    this._meta.className = 'ta-source__meta';
    actions.append(this._meta);

    this._link = document.createElement('a');
    this._link.className = 'ta-source__link';
    this._link.hidden = true;
    actions.append(this._link);

    this._copyButton = document.createElement('button');
    this._copyButton.type = 'button';
    this._copyButton.className = 'ta-source__copy';
    this._copyButton.setAttribute('aria-label', 'Copy source');
    this._copyLabel = document.createElement('span');
    this._copyLabel.className = 'ta-source__copy-label';
    this._copyLabel.textContent = 'Copy';
    this._copyButton.append(createSVGIcon('copy'), createSVGIcon('done'), this._copyLabel);
    this._copyButton.addEventListener('click', () => this._copyActive());
    actions.append(this._copyButton);

    this._copyStatus = document.createElement('span');
    this._copyStatus.className = 'ta-source__status';
    this._copyStatus.setAttribute('role', 'status');
    actions.append(this._copyStatus);

    head.append(actions);

    this._panel = document.createElement('div');
    this._panel.className = 'ta-source__body';
    this._panel.id = `${this._id}-panel`;
    if (this._files.length > 1) this._panel.setAttribute('role', 'tabpanel');

    this._pre = document.createElement('pre');
    this._pre.className = 'ta-source__pre';
    this._code = document.createElement('code');
    this._code.className = 'ta-source__code';
    this._pre.append(this._code);
    this._panel.append(this._pre);

    this.replaceChildren(head, this._panel);
    this._updateActiveState(false);
  }

  _onTabKeydown(event, index) {
    const count = this._tabs.length;
    if (count < 2) return;
    let next = null;
    if (event.key === 'ArrowRight') next = (index + 1) % count;
    else if (event.key === 'ArrowLeft') next = (index - 1 + count) % count;
    else if (event.key === 'Home') next = 0;
    else if (event.key === 'End') next = count - 1;
    if (next === null) return;
    event.preventDefault();
    this.select(next, true);
  }

  _updateActiveState(focusTab) {
    const file = this.activeFile;
    if (!file) return;

    this._tabs.forEach((tab, index) => {
      const selected = index === this._activeIndex;
      tab.setAttribute('aria-selected', selected ? 'true' : 'false');
      tab.tabIndex = selected ? 0 : -1;
      if (selected && focusTab) tab.focus();
    });

    if (this._tabs.length > 1 && this._panel) {
      this._panel.setAttribute('aria-labelledby', `${this._id}-tab-${this._activeIndex}`);
    }

    const langTag = DISPLAY_LANGUAGES[file.language] ?? (file.language !== 'text' ? file.language : '');
    const metaText = file.note || langTag;
    this._meta.textContent = metaText;
    this._meta.hidden = !metaText;

    if (file.href) {
      this._link.href = file.href;
      this._link.textContent = file.hrefLabel || 'Source';
      this._link.hidden = false;
    } else {
      this._link.hidden = true;
    }

    this._resetCopyState();
    this._renderActiveContent(file);
  }

  async _renderActiveContent(file) {
    const seq = ++this._renderSeq;

    let text = file.code;
    if (text === null && file.src) {
      this._code.classList.remove('hljs');
      this._code.textContent = `Loading ${file.name}…`;
      try {
        text = await fetchSource(file.src);
        file.code = text;
      } catch (error) {
        if (seq !== this._renderSeq) return;
        this._code.textContent = `Could not load ${file.name} (${error.message}).`;
        return;
      }
      if (seq !== this._renderSeq) return;
    }

    const source = text ?? '';
    const mod = await loadHighlighter();
    if (seq !== this._renderSeq) return;

    const highlighted = mod
      ? mod.highlightText(source, file.language, file.name)
      : { html: escapeHTML(source), language: null };

    this._code.classList.toggle('hljs', Boolean(highlighted.language));
    if (this._showLines) {
      const lines = splitHighlightedLines(highlighted.html);
      const start = file.startLine;
      const maxWidth = String(start + lines.length - 1).length;
      this._pre.style.setProperty('--ta-source-ln-ch', `${Math.max(2, maxWidth)}ch`);
      const fragment = document.createDocumentFragment();
      for (let i = 0; i < lines.length; i++) {
        const row = document.createElement('span');
        row.className = 'ta-code__line ta-source__line';
        const ln = document.createElement('span');
        ln.className = 'ta-code__ln ta-source__ln';
        ln.setAttribute('aria-hidden', 'true');
        ln.textContent = String(start + i);
        const content = document.createElement('span');
        content.className = 'ta-source__text';
        content.innerHTML = lines[i] || ' ';
        row.append(ln, content);
        fragment.append(row);
      }
      this._code.replaceChildren(fragment);
    } else {
      this._code.innerHTML = highlighted.html;
    }

    this._pre.scrollTop = 0;
    this._pre.scrollLeft = 0;
  }

  _resetCopyState() {
    clearTimeout(this._copyTimer);
    delete this.dataset.copied;
    if (this._copyLabel) this._copyLabel.textContent = 'Copy';
    if (this._copyStatus) this._copyStatus.textContent = '';
  }

  async _copyActive() {
    const file = this.activeFile;
    if (!file || typeof file.code !== 'string') return;
    if (!(await writeClipboard(file.code))) return;
    this.dataset.copied = 'true';
    this._copyLabel.textContent = 'Copied';
    this._copyStatus.textContent = `Copied ${file.name}`;
    clearTimeout(this._copyTimer);
    this._copyTimer = setTimeout(() => this._resetCopyState(), COPY_SHOWN_MS);
  }
}

if (typeof customElements !== 'undefined' && !customElements.get('ta-source')) {
  customElements.define('ta-source', SourceElement);
}
