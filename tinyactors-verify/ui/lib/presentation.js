// Structured values from chart data, trace events and findings. Treat field
// names, identity fields and labels as untrusted text, even in attributes.
const escape = value => String(value).replace(/[&<>"']/g, c => ({
  '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;',
})[c]);
const label = key => key.replace(/([a-z0-9])([A-Z])/g, '$1 $2').replace(/[._-]+/g, ' ').trim()
  .replace(/^./, c => c.toUpperCase()) || key || 'Unnamed field';
const record = value => value !== null && typeof value === 'object' && !Array.isArray(value);
const scalar = value => value === null || typeof value !== 'object';
const first = (value, keys) => keys.find(k => Object.hasOwn(value, k) && value[k] != null && scalar(value[k]) && value[k] !== '');
const identities = ['id', 'slug', 'key', 'name', 'path', 'sha', 'commit'];
const status = ['status', 'state', 'outcome', 'condition', 'revision', 'version', 'rev'];

// Compact plain text for a button or label. The full value is available
// through present(). An object must never become "[object Object]".
export function text(value) {
  if (value === null) return 'None';
  if (value === undefined) return 'Not set';
  if (typeof value === 'boolean') return value ? 'Yes' : 'No';
  if (value === '') return 'Empty text';
  if (scalar(value)) return String(value);
  if (Array.isArray(value)) return value.length === 1 ? '1 item' : value.length + ' items';
  const who = first(value, ['action', 'event', ...identities]);
  const what = first(value, status);
  if (who || what) return [who, what].filter(Boolean).map(k => text(value[k])).join(' · ');
  return count(value);
}

function count(value) {
  const n = Object.keys(value).length;
  return n + (Array.isArray(value) ? ' item' : ' field') + (n === 1 ? '' : 's');
}

function atom(value) {
  const type = value == null || value === '' ? 'empty' : typeof value;
  const title = value === null ? 'null' : typeof value;
  return `<span class="pv-value pv-${type}" title="${title}">${escape(text(value))}</span>`;
}

// Each collection item retains its original key or index alongside any
// business identity. v:key="files=slug" selects slug in preference to id.
export function present(value, meta = {}) {
  const keys = new Map(String(meta['v:key'] ?? '').split(/\s+/).filter(p => p.includes('=')).map(p => p.split('=')));
  const highlights = new Set(String(meta['v:highlight'] ?? '').split(/\s+/).filter(Boolean));
  const seen = new Set();

  function fields(data, path, collection) {
    if (scalar(data)) return atom(data);
    if (seen.has(data)) return '<span class="pv-empty">Repeated reference</span>';
    if (path.length >= 48) return '<span class="pv-empty">Nesting limit reached</span>';
    const array = Array.isArray(data);
    const entries = Object.entries(data);
    if (!entries.length) return `<span class="pv-empty">${array ? 'No items' : 'No fields'}</span>`;
    const top = !path.length && !array;
    if (top && highlights.size) entries.sort(([a],[b]) => Number(highlights.has(b)) - Number(highlights.has(a)));
    seen.add(data);
    const rows = entries.map(([k,v]) => {
      const nested = [...path,k];
      const important = top && highlights.has(k);
      const change = top ? meta.changed?.[k]?.step : undefined;
      const row = 'pv-row' + (important ? ' pv-important' : '') + (change != null ? ' pv-changed' : '');
      const index = array ? '#' + (Number(k) + 1) : label(k);
      const identity = record(v) && (array || keys.has(collection)) ? first(v, [keys.get(collection), ...identities].filter(Boolean)) : null;
      const title = identity ? text(v[identity]) : index;
      const heading = `<span class="pv-name" title="${escape(k)}">${escape(title)}</span>` +
        (identity && !array ? `<span class="pv-note">${escape(k)}</span>` : '') +
        (change != null ? `<span class="pv-note">Changed at step ${escape(change)}</span>` : '');
      if (scalar(v)) return `<div class="${row}"><div>${heading}</div>${atom(v)}</div>`;
      const mark = record(v) && first(v, status);
      const summary = mark ? `${label(mark)} · ${text(v[mark])}` : count(v);
      const open = top && (important || Object.keys(v).length <= 5) ? ' open' : '';
      const key = nested.map(x => x.replaceAll('~', '~0').replaceAll('/', '~1')).join('/');
      return `<details class="${row}" data-field="${escape(key)}"${open}><summary>${heading}<span class="pv-note${mark ? '' : ' pv-count'}">${escape(summary)}</span></summary>${fields(v, nested, k)}</details>`;
    });
    seen.delete(data);
    return `<div class="pv-fields">${rows.join('')}</div>`;
  }
  return `<div class="presentation">${fields(value, [])}</div>`;
}
