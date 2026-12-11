// <ta-protocol-log>: live host-protocol wire inspector for CBOR frames.
//
//   const log = document.querySelector('ta-protocol-log');
//   log.push({ tag: 0, id: 3, method: 'chess.render', payload: ..., cbor: bytes, elapsedMS: 16.3, fuel: 1338371 });
//   log.setStatus({ state: 'parked', id: 3, method: 'chess.render' });
//
// Displays bidirectional frames from the tinyscript host protocol (version 1):
//   0 = sync request       (guest -> host)
//   1 = async request      (guest -> host)
//   2 = value reply        (host  -> guest)
//   3 = thrown reply       (host  -> guest)
//   4 = notification       (guest -> host)
//
// Icons are from lucide-static v0.460.0 (ISC). Writes into light DOM so the
// site stylesheet styles it (.proto-log*).

const SVG_NS = 'http://www.w3.org/2000/svg';

// Exact paths from lucide-static v0.460.0 (ISC).
export const LUCIDE_ICONS = Object.freeze({
  'arrow-left': [
    ['path', { d: 'm12 19-7-7 7-7' }],
    ['path', { d: 'M19 12H5' }],
  ],
  'arrow-right': [
    ['path', { d: 'M5 12h14' }],
    ['path', { d: 'm12 5 7 7-7 7' }],
  ],
  'arrow-left-right': [
    ['path', { d: 'M8 3 4 7l4 4' }],
    ['path', { d: 'M4 7h16' }],
    ['path', { d: 'm16 21 4-4-4-4' }],
    ['path', { d: 'M20 17H4' }],
  ],
  'arrow-up-right': [
    ['path', { d: 'M7 7h10v10' }],
    ['path', { d: 'M7 17 17 7' }],
  ],
  'corner-down-right': [
    ['polyline', { points: '15 10 20 15 15 20' }],
    ['path', { d: 'M4 4v7a4 4 0 0 0 4 4h12' }],
  ],
  zap: [
    ['path', { d: 'M4 14a1 1 0 0 1-.78-1.63l9.9-10.2a.5.5 0 0 1 .86.46l-1.92 6.02A1 1 0 0 0 13 10h7a1 1 0 0 1 .78 1.63l-9.9 10.2a.5.5 0 0 1-.86-.46l1.92-6.02A1 1 0 0 0 11 14z' }],
  ],
  'circle-alert': [
    ['circle', { cx: '12', cy: '12', r: '10' }],
    ['line', { x1: '12', x2: '12', y1: '8', y2: '12' }],
    ['line', { x1: '12', x2: '12.01', y1: '16', y2: '16' }],
  ],
  bell: [
    ['path', { d: 'M6 8a6 6 0 0 1 12 0c0 7 3 9 3 9H3s3-2 3-9' }],
    ['path', { d: 'M10.3 21a1.94 1.94 0 0 0 3.4 0' }],
  ],
  'chevron-right': [
    ['path', { d: 'm9 18 6-6-6-6' }],
  ],
  'chevron-down': [
    ['path', { d: 'm6 9 6 6 6-6' }],
  ],
});

export const FRAME_META = Object.freeze({
  0: { id: 'request', icon: 'arrow-left', name: 'sync request', direction: 'guest-to-host', tone: 'guest' },
  1: { id: 'async-request', icon: 'zap', name: 'async request', direction: 'guest-to-host', tone: 'guest' },
  2: { id: 'reply', icon: 'corner-down-right', name: 'value reply', direction: 'host-to-guest', tone: 'host' },
  3: { id: 'thrown-reply', icon: 'circle-alert', name: 'thrown reply', direction: 'host-to-guest', tone: 'error' },
  4: { id: 'notification', icon: 'bell', name: 'notification', direction: 'guest-to-host', tone: 'note' },
});

function lucideIcon(name, className = 'proto-log__icon', size = 14) {
  const svg = document.createElementNS(SVG_NS, 'svg');
  svg.setAttribute('class', className);
  svg.setAttribute('width', String(size));
  svg.setAttribute('height', String(size));
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('fill', 'none');
  svg.setAttribute('stroke', 'currentColor');
  svg.setAttribute('stroke-width', '2');
  svg.setAttribute('stroke-linecap', 'round');
  svg.setAttribute('stroke-linejoin', 'round');
  svg.setAttribute('aria-hidden', 'true');
  svg.setAttribute('focusable', 'false');
  for (const [shape, attrs] of LUCIDE_ICONS[name] || []) {
    const node = document.createElementNS(SVG_NS, shape);
    for (const [k, v] of Object.entries(attrs)) node.setAttribute(k, v);
    svg.append(node);
  }
  return svg;
}

export function formatBytes(n) {
  const bytes = Number(n) || 0;
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${bytes} B`;
}

export function formatHexPreview(bytes, maxBytes = 24) {
  if (!bytes || bytes.length === 0) return '';
  const view = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  const limit = Math.min(view.length, maxBytes);
  const parts = [];
  for (let i = 0; i < limit; i++) {
    parts.push(view[i].toString(16).padStart(2, '0'));
  }
  return view.length > maxBytes ? `${parts.join(' ')} … (+${view.length - maxBytes} B)` : parts.join(' ');
}

function formatCompactValue(value, depth = 0) {
  if (value === null) return 'null';
  if (value === undefined) return 'undefined';
  if (typeof value === 'boolean' || typeof value === 'number') return String(value);
  if (typeof value === 'string') {
    if (value.length > 48) return `"${value.slice(0, 28)}…" (${formatBytes(value.length)})`;
    return JSON.stringify(value);
  }
  if (Array.isArray(value)) {
    if (value.length === 0) return '[]';
    if (depth >= 2) return `[…${value.length}]`;
    const items = value.slice(0, 3).map((item) => formatCompactValue(item, depth + 1));
    if (value.length > 3) items.push(`+${value.length - 3}`);
    return `[${items.join(', ')}]`;
  }
  if (typeof value === 'object') {
    const entries = Object.entries(value);
    if (entries.length === 0) return '{}';
    if (depth >= 2) return `{…${entries.length}}`;
    const pairs = entries.slice(0, 4).map(([k, v]) => `${k}: ${formatCompactValue(v, depth + 1)}`);
    if (entries.length > 4) pairs.push(`+${entries.length - 4}`);
    return `{ ${pairs.join(', ')} }`;
  }
  return String(value);
}

export function summarizePayload(payload) {
  if (payload === undefined) return '';
  return formatCompactValue(payload, 0);
}

export function sanitizeForDisplay(value, depth = 0) {
  if (value === null || value === undefined) return value;
  if (typeof value === 'string') {
    if (value.length > 140) return `${value.slice(0, 64)}… (${formatBytes(value.length)})`;
    return value;
  }
  if (typeof value !== 'object') return value;
  if (value instanceof Uint8Array) return `<bytes ${formatBytes(value.length)}>`;
  if (depth >= 3) {
    return Array.isArray(value) ? `[Array(${value.length})]` : `{Object(${Object.keys(value).length})}`;
  }
  if (Array.isArray(value)) {
    const out = value.slice(0, 8).map((v) => sanitizeForDisplay(v, depth + 1));
    if (value.length > 8) out.push(`… +${value.length - 8} more`);
    return out;
  }
  const out = {};
  const entries = Object.entries(value);
  for (const [k, v] of entries.slice(0, 12)) {
    out[k] = sanitizeForDisplay(v, depth + 1);
  }
  if (entries.length > 12) out['…'] = `+${entries.length - 12} keys`;
  return out;
}

export function normalizeFrame(raw, seq = 1) {
  const tag = Number.isInteger(raw?.tag) && FRAME_META[raw.tag] ? raw.tag : 0;
  const meta = FRAME_META[tag];
  const id = raw?.id !== undefined && raw?.id !== null && tag !== 4 ? Number(raw.id) : null;
  const method = raw?.method ? String(raw.method) : '';
  const cbor = raw?.cbor instanceof Uint8Array ? raw.cbor : null;
  const bytes = Number.isFinite(raw?.bytes) ? Number(raw.bytes) : (cbor ? cbor.length : 0);
  const summary = typeof raw?.summary === 'string' && raw.summary.length > 0
    ? raw.summary
    : summarizePayload(raw?.payload);
  const hex = typeof raw?.hex === 'string' && raw.hex.length > 0
    ? raw.hex
    : (cbor ? formatHexPreview(cbor, 24) : '');
  const tuple = tag === 4
    ? [tag, method, sanitizeForDisplay(raw?.payload ?? [])]
    : (tag === 2 || tag === 3)
      ? [tag, id, sanitizeForDisplay(raw?.payload)]
      : [tag, id, method, sanitizeForDisplay(raw?.payload ?? [])];
  return {
    seq,
    tag,
    meta,
    id,
    method,
    summary,
    bytes,
    hex,
    tuple,
    elapsedMS: Number.isFinite(raw?.elapsedMS) ? Number(raw.elapsedMS) : null,
    fuel: Number.isFinite(raw?.fuel) ? Number(raw.fuel) : null,
    fresh: Boolean(raw?.fresh),
  };
}

function el(tag, attrs = {}, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(attrs)) {
    if (value === undefined || value === null || value === false) continue;
    node.setAttribute(key, value === true ? '' : String(value));
  }
  for (const child of children) {
    if (child !== null && child !== undefined && child !== false) node.append(child);
  }
  return node;
}

export class ProtocolLog extends HTMLElement {
  #frames = [];
  #seq = 0;
  #expandedSeq = null;
  #status = { state: 'booting', label: 'waiting for first frame' };

  connectedCallback() {
    this.classList.add('proto-log');
    this.render();
  }

  get frames() {
    return this.#frames;
  }

  set frames(list) {
    this.#frames = [];
    this.#seq = 0;
    this.#expandedSeq = null;
    if (Array.isArray(list)) {
      for (const item of list) this.#appendFrame(item, false);
    }
    this.render();
    this.#scrollToBottom();
  }

  get maxEntries() {
    const raw = Number(this.getAttribute('max-entries'));
    return Number.isFinite(raw) && raw > 0 ? raw : 40;
  }

  setStatus(status) {
    if (!status) return;
    if (typeof status === 'string') {
      this.#status = { state: status, label: status };
    } else {
      this.#status = {
        state: status.state || 'parked',
        label: status.label || (status.id ? `${status.state || 'parked'} on #${status.id}` : (status.state || 'idle')),
      };
    }
    this.render();
  }

  push(frameOrFrames) {
    const list = Array.isArray(frameOrFrames) ? frameOrFrames : [frameOrFrames];
    for (const item of list) this.#appendFrame(item, true);
    this.render();
    this.#scrollToBottom();
  }

  clear() {
    this.#frames = [];
    this.#expandedSeq = null;
    this.render();
  }

  #appendFrame(raw, fresh) {
    this.#seq += 1;
    this.#frames.push(normalizeFrame({ ...raw, fresh }, this.#seq));
    const cap = this.maxEntries;
    if (this.#frames.length > cap) {
      this.#frames.splice(0, this.#frames.length - cap);
    }
  }

  #scrollToBottom() {
    const list = this.querySelector('.proto-log__list');
    if (list) list.scrollTop = list.scrollHeight;
  }

  render() {
    if (!this.isConnected) return;
    const prevScroll = this.querySelector('.proto-log__list')?.scrollTop ?? null;
    this.replaceChildren();

    const specHref = this.getAttribute('spec-href');
    const ariaLabel = this.getAttribute('label') || 'Host protocol frames';

    const header = el('div', { class: 'proto-log__head' },
      el('span', { class: 'proto-log__title' },
        el('span', {
          class: `proto-log__dot proto-log__dot--${this.#status.state}`,
          'aria-hidden': 'true',
        }),
        el('span', { class: 'proto-log__pair' },
          'Host',
          lucideIcon('arrow-left-right', 'proto-log__pair-icon', 12),
          'Guest',
        ),
        el('span', { class: 'proto-log__state' }, this.#status.label),
      ),
      el('span', { class: 'proto-log__meta' },
        el('span', { class: 'proto-log__count' }, `${this.#frames.length} ${this.#frames.length === 1 ? 'frame' : 'frames'}`),
        ...(specHref ? [
          el('a', { class: 'proto-log__spec', href: specHref },
            'spec',
            lucideIcon('arrow-up-right', 'proto-log__spec-icon', 12),
          ),
        ] : []),
      ),
    );

    const list = el('div', { class: 'proto-log__list', role: 'list', 'aria-label': ariaLabel });

    if (this.#frames.length === 0) {
      list.append(el('div', { class: 'proto-log__empty' }, 'Waiting for CBOR host frames…'));
    } else {
      for (const frame of this.#frames) {
        const isOpen = this.#expandedSeq === frame.seq;
        const dirText = frame.meta.direction === 'guest-to-host' ? 'guest to host' : 'host to guest';
        const kindLabel = `${frame.meta.name} (${dirText})`;
        const item = el('div', {
          class: `proto-log__item proto-log__item--${frame.meta.tone}${frame.fresh ? ' is-fresh' : ''}${isOpen ? ' is-open' : ''}`,
          role: 'listitem',
        });
        frame.fresh = false;

        const mainBits = [];
        if (frame.method && (frame.tag === 0 || frame.tag === 1 || frame.tag === 4)) {
          mainBits.push(el('span', { class: 'proto-log__method' }, frame.method));
        }
        if (frame.summary) {
          mainBits.push(el('span', { class: 'proto-log__summary' }, frame.summary));
        }

        const row = el('button', {
          type: 'button',
          class: 'proto-log__row',
          'aria-expanded': isOpen ? 'true' : 'false',
        },
          el('span', {
            class: `proto-log__tag proto-log__tag--${frame.meta.tone}`,
            title: kindLabel,
            role: 'img',
            'aria-label': kindLabel,
          }, lucideIcon(frame.meta.icon, 'proto-log__tag-icon', 13)),
          el('span', { class: 'proto-log__id' }, frame.id !== null ? `#${frame.id}` : '—'),
          el('span', { class: 'proto-log__body' }, ...mainBits),
          el('span', { class: 'proto-log__bytes' }, formatBytes(frame.bytes)),
          el('span', { class: 'proto-log__chev', 'aria-hidden': 'true' },
            lucideIcon(isOpen ? 'chevron-down' : 'chevron-right', 'proto-log__chev-icon', 13),
          ),
        );

        row.addEventListener('click', () => {
          const opening = this.#expandedSeq !== frame.seq;
          this.#expandedSeq = opening ? frame.seq : null;
          this.render();
          if (opening) {
            const opened = this.querySelector('.proto-log__item.is-open');
            if (opened) opened.scrollIntoView({ block: 'nearest' });
          }
        });

        item.append(row);

        if (isOpen) {
          const metaParts = [
            `tag ${frame.tag} (${frame.meta.name})`,
            dirText,
            formatBytes(frame.bytes),
          ];
          if (frame.elapsedMS !== null) metaParts.push(`${frame.elapsedMS.toFixed(1)} ms`);
          if (frame.fuel !== null) metaParts.push(`${frame.fuel.toLocaleString('en-US')} fuel`);

          const detail = el('div', { class: 'proto-log__detail' },
            el('div', { class: 'proto-log__detail-meta' }, metaParts.join(' · ')),
            el('pre', { class: 'proto-log__tuple' }, JSON.stringify(frame.tuple, null, 2)),
            ...(frame.hex ? [
              el('div', { class: 'proto-log__wire' },
                el('span', { class: 'proto-log__wire-label' }, 'CBOR'),
                el('code', { class: 'proto-log__hex' }, frame.hex),
              ),
            ] : []),
          );
          item.append(detail);
        }

        list.append(item);
      }
    }

    this.append(header, list);
    if (prevScroll !== null && this.#expandedSeq !== null) {
      list.scrollTop = prevScroll;
    }
  }
}

if (typeof customElements !== 'undefined' && !customElements.get('ta-protocol-log')) {
  customElements.define('ta-protocol-log', ProtocolLog);
}
