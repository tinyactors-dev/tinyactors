import { text } from './presentation.js';

// An actor's data model as things: a collection of records (posts, notes,
// commits, an outbox) becomes items keyed by their identity, each with the
// one field that says where it is (its revision, status or state).
//
// The key is the first of KEYS a record has, else its key in the object
// that holds it, else its place in the array. World metadata can name it
// per variable: `v:key="files=slug"` on the part (ui/README.md, "Metadata").

const KEYS = ['id', 'slug', 'key', 'name', 'path', 'sha', 'commit'];
const MARKS = ['revision', 'rev', 'version', 'sha', 'commit', 'status', 'state', 'outcome', 'condition'];

// Text that says nothing a person reads at a glance: an address, a URL.
const plumbing = (v) => typeof v === 'string' && /^(tinyactors|https?):\/\//.test(v);
// A long hex string (a revision, a hash) shortened as git does.
const short = (v) => (typeof v === 'string' ? v.replace(/[0-9a-f]{12,}/gi, (h) => h.slice(0, 7)) : v);

// "name=value name=value" from a part's metadata attribute.
const pairs = (text) => Object.fromEntries(String(text ?? '').split(/\s+/).filter(Boolean).map((p) => p.split('=')));

// One item's mark: its revision or status, or a scalar's value; nothing for a long text.
function mark(value) {
  if (value === null || value === undefined) return '';
  if (typeof value !== 'object') {
    const v = short(value);
    return typeof v === 'string' && v.length > 14 ? `${v.length} ch` : String(v);
  }
  const field = MARKS.find((k) => value[k] !== undefined && value[k] !== null && typeof value[k] !== 'object');
  return field ? String(short(value[field])) : '';
}

// Whether an object is a map of like things (every value an object, or every value a scalar), not a record.
const isMap = (o) => {
  if ([...KEYS, ...MARKS, 'kind', 'type', 'event'].some((k) => k in o)) return false; // a record names its own fields
  const values = Object.values(o);
  if (!values.length) return true;
  const objects = values.filter((v) => v && typeof v === 'object').length;
  return (objects === values.length || objects === 0) && values.every((v) => typeof v === typeof values[0] || v === null);
};

// [{ name, kind: 'collection', items: [{ key, mark, value }] } | { name, kind: 'value', text, value }], in the chart's order.
export function things(variables, meta = {}) {
  const keys = pairs(meta['v:key']);
  const out = [];
  for (const [name, value] of Object.entries(variables ?? {})) {
    if (value === null || value === undefined || plumbing(value)) continue;
    if (Array.isArray(value) && value.some((v) => v && typeof v === 'object')) {
      out.push({ name, kind: 'collection', items: value.map((v, i) => ({ key: String(v?.[keys[name]] ?? KEYS.map((k) => v?.[k]).find((k) => k !== undefined && typeof k !== 'object') ?? i), mark: mark(v), value: v })) });
    } else if (Array.isArray(value)) {
      out.push({ name, kind: 'collection', items: value.filter((v) => !plumbing(v)).map((v, i) => ({ key: String(short(v)), mark: '', value: v, i })) });
    } else if (typeof value === 'object' && isMap(value)) {
      out.push({ name, kind: 'collection', items: Object.entries(value).map(([k, v]) => ({ key: String(short(k)), mark: mark(v), value: v })) });
    } else if (typeof value === 'object') {
      out.push({ name, kind: 'value', text: mark(value) || text(value), value });
    } else {
      out.push({ name, kind: 'value', text: String(mark(value)), value });
    }
  }
  return out;
}

// The variables worth a glance first: collections with something in them, records with a revision or status
// before plain lists, bigger before smaller; then the rest in the chart's order.
export function ranked(list) {
  const score = (t) => (t.kind !== 'collection' || !t.items.length ? -1 : (t.items.some((i) => i.mark) ? 2 : 1) + Math.min(t.items.length, 50) / 100);
  return [...list].sort((a, b) => score(b) - score(a));
}

// Whether an actor holds anything worth showing at a glance: a collection with something in it.
export const holds = (variables) => things(variables).some((t) => t.kind === 'collection' && t.items.length);
