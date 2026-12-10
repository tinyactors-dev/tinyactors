// Native Popover source code viewer for kit sites (<ta-source> inside a
// viewport-clamped popover="auto" dialog).
//
// Progressive enhancement: any link or button with [data-source-popover]
// opens an inline, syntax-highlighted <ta-source> box instead of navigating
// away. Modified clicks (Cmd/Ctrl/Shift/Alt) and no-JS browsers still follow
// the element's href. The href is also preserved inside the <ta-source> header
// (e.g. "GitHub ↗") so readers who want the full repository can still click
// through.
//
// Supported trigger attributes:
//   data-source-popover            marks an element as a trigger
//   data-src / data-source-src     URL to fetch (cached by <ta-source>)
//   data-source-file               filename shown in header (inferred from src/text)
//   data-source-language           explicit language (inferred from filename if omitted)
//   data-source-note               optional short note shown in header
//   data-source-start-line         starting line number (default 1)
//   data-source-lines              "false" to hide line numbers (default shown)
//   data-source-href-label         label for the external href link
//   data-source-files              JSON array of file descriptors for multi-file tabs
//   data-source-template           CSS selector for an inline <script type="text/plain">
//
// Imperative API:
//   import { openSourcePopover, closeSourcePopover } from '/assets/components/source-popover.mjs';

const POPOVER_ID = 'ta-source-popover';

function basenameFromURL(url = '') {
  const clean = String(url ?? '').split(/[?#]/, 1)[0];
  const parts = clean.split('/').filter(Boolean);
  return parts.length ? parts[parts.length - 1] : '';
}

function defaultHrefLabel(href = '') {
  const value = String(href ?? '');
  if (!value) return '';
  if (/^https?:\/\/(?:www\.)?github\.com\//i.test(value)) return 'GitHub ↗';
  return 'Source ↗';
}

function readAttr(source, attrName, propName) {
  if (!source) return '';
  if (typeof source.getAttribute === 'function') {
    return source.getAttribute(attrName) ?? '';
  }
  const value = source[propName];
  return value === undefined || value === null ? '' : String(value);
}

/**
 * Parses a trigger element (or plain descriptor object) into normalized
 * <ta-source> file descriptors and viewer options.
 */
export function parseSourcePopoverTrigger(source, templateResolver = null) {
  if (!source) return { files: [], lines: true, label: 'Source code' };

  const isElement = typeof source.getAttribute === 'function';
  const rawFiles = isElement
    ? source.getAttribute('data-source-files')
    : (Array.isArray(source.files) ? source.files : source.filesJSON);

  const linesAttr = readAttr(source, 'data-source-lines', 'lines').trim().toLowerCase();
  const lines = linesAttr !== 'false' && linesAttr !== '0' && source.lines !== false;
  const href = readAttr(source, 'href', 'href').trim();
  const hrefLabelAttr = readAttr(source, 'data-source-href-label', 'hrefLabel').trim();
  const label = readAttr(source, 'data-source-label', 'label').trim() || 'Source code';

  if (rawFiles) {
    let parsed = rawFiles;
    if (typeof rawFiles === 'string') {
      try {
        parsed = JSON.parse(rawFiles);
      } catch {
        parsed = [];
      }
    }
    if (Array.isArray(parsed) && parsed.length > 0) {
      const files = parsed
        .filter((entry) => entry && typeof entry === 'object')
        .map((entry, index) => {
          const entryHref = entry.href ? String(entry.href) : (index === 0 ? href : '');
          return {
            name: entry.name || entry.file || basenameFromURL(entry.src) || `file-${index + 1}`,
            language: entry.language || '',
            code: typeof entry.code === 'string' ? entry.code : null,
            src: entry.src ? String(entry.src) : null,
            note: entry.note ? String(entry.note) : '',
            href: entryHref,
            hrefLabel: entry.hrefLabel || hrefLabelAttr || defaultHrefLabel(entryHref),
            startLine: entry.startLine ?? 1,
          };
        });
      return { files, lines, label };
    }
  }

  const src = (readAttr(source, 'data-src', 'src') || readAttr(source, 'data-source-src', 'sourceSrc')).trim();
  const templateSelector = readAttr(source, 'data-source-template', 'template').trim();
  let code = typeof source.code === 'string' ? source.code : null;
  if (code === null && templateSelector) {
    const resolver = templateResolver || ((sel) => (typeof document !== 'undefined' ? document.querySelector(sel) : null));
    const tpl = resolver(templateSelector);
    if (tpl) code = tpl.textContent.replace(/^\n/, '');
  }

  if (!src && code === null) {
    return { files: [], lines, label };
  }

  const textLabel = (isElement ? source.textContent : (source.text || '')).trim();
  const file = readAttr(source, 'data-source-file', 'file').trim()
    || basenameFromURL(src)
    || textLabel
    || 'source.txt';
  const language = (readAttr(source, 'data-source-language', 'language') || readAttr(source, 'data-source-lang', 'lang')).trim();
  const note = readAttr(source, 'data-source-note', 'note').trim();
  const startLineRaw = readAttr(source, 'data-source-start-line', 'startLine').trim();
  const startLine = startLineRaw ? Number(startLineRaw) : 1;

  return {
    files: [{
      name: file,
      language,
      code,
      src: src || null,
      note,
      href,
      hrefLabel: hrefLabelAttr || defaultHrefLabel(href),
      startLine: Number.isFinite(startLine) && startLine > 0 ? Math.floor(startLine) : 1,
    }],
    lines,
    label,
  };
}

let sourceComponentPromise = null;
function ensureSourceComponent() {
  if (!sourceComponentPromise) {
    sourceComponentPromise = import('./source.mjs');
  }
  return sourceComponentPromise;
}

let panelEl = null;
let viewerEl = null;
let closeBtnEl = null;
let activeTrigger = null;
let initialized = false;

function setExpanded(trigger, expanded) {
  if (trigger && typeof trigger.setAttribute === 'function') {
    trigger.setAttribute('aria-expanded', String(expanded));
  }
}

function positionPanel(panel, anchorEl) {
  if (!panel || !anchorEl || !panel.matches(':popover-open')) return;
  const anchor = anchorEl.getBoundingClientRect();
  const gutter = 12;
  const gap = 10;
  let topFloor = gutter;
  for (const nav of document.querySelectorAll('header, .site-header, .subnav, .compare-subnav')) {
    const pos = getComputedStyle(nav).position;
    if (pos === 'sticky' || pos === 'fixed') {
      const r = nav.getBoundingClientRect();
      if (r.height > 0 && r.bottom > topFloor && r.top <= topFloor) {
        topFloor = Math.ceil(r.bottom) + 8;
      }
    }
  }
  const spaceBelow = window.innerHeight - anchor.bottom - gap - gutter;
  const spaceAbove = anchor.top - gap - topFloor;
  const placeAbove = spaceBelow < 240 && spaceAbove > spaceBelow;
  const available = Math.max(180, Math.min(520, placeAbove ? spaceAbove : spaceBelow));

  if (viewerEl) {
    const headHeight = viewerEl.querySelector('.ta-source__head')?.getBoundingClientRect().height || 42;
    const codeMax = Math.max(120, Math.floor(available - headHeight - 4));
    viewerEl.style.setProperty('--ta-source-max-height', `${codeMax}px`);
  }

  const { width, height } = panel.getBoundingClientRect();
  const desiredTop = placeAbove ? (anchor.top - gap - height) : (anchor.bottom + gap);
  const desiredLeft = anchor.left + (anchor.width / 2) - (width / 2);
  const left = Math.max(gutter, Math.min(desiredLeft, window.innerWidth - width - gutter));
  const top = Math.max(topFloor, Math.min(desiredTop, window.innerHeight - height - gutter));
  panel.style.left = `${Math.round(left)}px`;
  panel.style.top = `${Math.round(top)}px`;
}

function attachCloseButton() {
  if (!viewerEl || !closeBtnEl) return;
  const actions = viewerEl.querySelector('.ta-source__actions');
  if (actions && closeBtnEl.parentElement !== actions) {
    actions.append(closeBtnEl);
  }
}

function getOrCreatePanel() {
  if (panelEl) return panelEl;

  panelEl = document.createElement('div');
  panelEl.id = POPOVER_ID;
  panelEl.className = 'source-popover';
  panelEl.setAttribute('popover', 'auto');
  panelEl.setAttribute('role', 'dialog');
  panelEl.setAttribute('aria-label', 'Source code');

  viewerEl = document.createElement('ta-source');
  viewerEl.setAttribute('lines', '');
  viewerEl.setAttribute('max-height', 'min(62vh, 30rem)');
  panelEl.append(viewerEl);

  closeBtnEl = document.createElement('button');
  closeBtnEl.type = 'button';
  closeBtnEl.className = 'source-popover__close';
  closeBtnEl.setAttribute('aria-label', 'Close source');
  closeBtnEl.textContent = '×';
  closeBtnEl.addEventListener('click', () => closeSourcePopover());

  const reposition = () => positionPanel(panelEl, activeTrigger);

  // Re-clamp when lazy-fetched source code arrives and changes panel height.
  if (typeof ResizeObserver === 'function') {
    const observer = new ResizeObserver(() => reposition());
    observer.observe(panelEl);
  }

  panelEl.addEventListener('toggle', (event) => {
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

  document.body.append(panelEl);
  return panelEl;
}

/** Closes the source popover if open. */
export function closeSourcePopover() {
  if (panelEl && panelEl.matches(':popover-open')) {
    panelEl.hidePopover();
  }
}

/** Opens the source popover anchored to `trigger` with one or more file descriptors. */
export async function openSourcePopover(trigger, filesOrDescriptor, options = {}) {
  if (typeof HTMLElement === 'undefined' || typeof HTMLElement.prototype.showPopover !== 'function') {
    return false;
  }

  const files = Array.isArray(filesOrDescriptor) ? filesOrDescriptor : [filesOrDescriptor];
  if (!files.length) return false;

  const panel = getOrCreatePanel();
  if (panel.matches(':popover-open') && activeTrigger === trigger && !options.forceOpen) {
    panel.hidePopover();
    return true;
  }

  await ensureSourceComponent();

  setExpanded(activeTrigger, false);
  activeTrigger = trigger;
  if (trigger && typeof trigger.setAttribute === 'function') {
    trigger.setAttribute('aria-haspopup', 'dialog');
    trigger.setAttribute('aria-controls', POPOVER_ID);
  }

  panel.setAttribute('aria-label', options.label || files[0]?.name || 'Source code');
  viewerEl.setFiles(files, {
    lines: options.lines !== false,
    maxHeight: options.maxHeight || 'min(62vh, 30rem)',
    label: options.label || 'Source files',
    active: options.active ?? 0,
  });
  attachCloseButton();

  if (!panel.matches(':popover-open')) {
    panel.showPopover();
  }
  setExpanded(activeTrigger, true);
  requestAnimationFrame(() => positionPanel(panel, activeTrigger));
  return true;
}

function enhanceExistingTriggers() {
  for (const trigger of document.querySelectorAll('[data-source-popover]')) {
    trigger.classList.add('source-trigger');
    trigger.setAttribute('aria-haspopup', 'dialog');
    trigger.setAttribute('aria-expanded', 'false');
    trigger.setAttribute('aria-controls', POPOVER_ID);
  }
}

function init() {
  if (initialized) return;
  initialized = true;
  enhanceExistingTriggers();

  document.addEventListener('click', (event) => {
    if (event.metaKey || event.ctrlKey || event.shiftKey || event.altKey || event.button !== 0) return;
    const trigger = event.target?.closest?.('[data-source-popover]');
    if (!trigger || (panelEl && panelEl.contains(trigger))) return;

    const parsed = parseSourcePopoverTrigger(trigger);
    if (!parsed.files.length) return;

    event.preventDefault();
    openSourcePopover(trigger, parsed.files, {
      lines: parsed.lines,
      label: parsed.label,
    });
  });
}

if (typeof document !== 'undefined' && typeof HTMLElement !== 'undefined' && typeof HTMLElement.prototype.showPopover === 'function') {
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init, { once: true });
  } else {
    init();
  }
}
