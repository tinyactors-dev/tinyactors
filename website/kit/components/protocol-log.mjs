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
// Writes into its own light DOM so the site stylesheet styles it (.proto-log*).

export const FRAME_META = Object.freeze({
  0: { id: 'request', badge: 'REQ', name: 'sync request', direction: 'guest-to-host', arrow: '←', tone: 'guest' },
  1: { id: 'async-request', badge: 'ASYNC', name: 'async request', direction: 'guest-to-host', arrow: '←', tone: 'guest' },
  2: { id: 'reply', badge: 'REPLY', name: 'value reply', direction: 'host-to-guest', arrow: '→', tone: 'host' },
  3: { id: 'thrown-reply', badge: 'ERR', name: 'thrown reply', direction: 'host-to-guest', arrow: '→', tone: 'error' },
  4: { id: 'notification', badge: 'NOTE', name: 'notification', direction: 'guest-to-host', arrow: '←', tone: 'note' },
});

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
        el('span', { class: 'proto-log__pair' }, 'Host ↔ Guest'),
        el('span', { class: 'proto-log__state' }, this.#status.label),
      ),
      el('span', { class: 'proto-log__meta' },
        el('span', { class: 'proto-log__count' }, `${this.#frames.length} ${this.#frames.length === 1 ? 'frame' : 'frames'}`),
        ...(specHref ? [el('a', { class: 'proto-log__spec', href: specHref }, 'spec ↗')] : []),
      ),
    );

    const list = el('div', { class: 'proto-log__list', role: 'list', 'aria-label': ariaLabel });

    if (this.#frames.length === 0) {
      list.append(el('div', { class: 'proto-log__empty' }, 'Waiting for CBOR host frames…'));
    } else {
      for (const frame of this.#frames) {
        const isOpen = this.#expandedSeq === frame.seq;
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
          el('span', { class: `proto-log__tag proto-log__tag--${frame.meta.tone}` },
            el('span', { class: 'proto-log__arrow', 'aria-hidden': 'true' }, frame.meta.arrow),
            frame.meta.badge,
          ),
          el('span', { class: 'proto-log__id' }, frame.id !== null ? `#${frame.id}` : '—'),
          el('span', { class: 'proto-log__body' }, ...mainBits),
          el('span', { class: 'proto-log__bytes' }, formatBytes(frame.bytes)),
          el('span', { class: 'proto-log__chev', 'aria-hidden': 'true' }, isOpen ? '▾' : '▸'),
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
            frame.meta.direction === 'guest-to-host' ? 'guest → host' : 'host → guest',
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
