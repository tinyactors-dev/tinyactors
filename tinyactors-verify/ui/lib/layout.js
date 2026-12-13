// Where each part of the world sits, in world units: stars by rank along the
// links (drivers first, then what they reach), monitors above what they
// watch, Verify's own actors below. Deterministic: the same world gives the
// same sky.
export const STAR = { application: 34, processor: 28, driver: 22, monitor: 20, verify: 16 };
export const PLANET = 12;
export const ORBIT = 96;
const RANK = 560;
const ROW = 500;
const COLUMN = 4;

// The part a link's sends come from. `from` is a part, an actor's name, or a
// prefix of actors' names ending in `*` (`phone.*`); absent, any part may send.
export function senderOf(store, link) {
  const from = link.from;
  if (!from) return undefined;
  if (store.parts.has(from) && store.parts.get(from).kind !== 'link') return from;
  const prefix = from.endsWith('*') ? from.slice(0, -1) : undefined;
  const matches = (name) => name && (prefix !== undefined ? name.startsWith(prefix) : name === from);
  const groups = [...store.actors.values()].filter((a) => matches(a.name) && store.parts.get(a.group)?.kind !== 'link' && a.group !== 'verify').map((a) => a.group);
  const kind = (g) => store.parts.get(g)?.kind;
  const named = [...store.parts.values()].filter((p) => p.kind !== 'link' && matches(p.name)).map((p) => p.name);
  // an application's actors before a driver or processor of that name
  return groups.find((g) => kind(g) === 'application') ?? groups[0] ?? named[0];
}

export function layout(store) {
  const parts = [...store.parts.values()].filter((p) => p.kind !== 'link');
  const links = [...store.links.values()].map((l) => ({ ...l, from: senderOf(store, l) }));
  const rank = new Map();
  for (const p of parts) if (p.kind === 'driver') rank.set(p.name, 0);
  for (const p of parts) if (p.kind === 'application' && !links.some((l) => l.to === p.name)) rank.set(p.name, 1);
  for (let changed = true; changed;) {
    changed = false;
    for (const l of links) if (rank.has(l.from) && !rank.has(l.to)) { rank.set(l.to, rank.get(l.from) + 1); changed = true; }
  }
  const last = Math.max(1, ...rank.values());
  for (const p of parts) if (!rank.has(p.name) && (p.kind === 'application' || p.kind === 'processor')) rank.set(p.name, p.kind === 'processor' ? last + 1 : 1);

  const pos = new Map();
  const ranks = new Map();
  for (const p of parts) if (rank.has(p.name)) (ranks.get(rank.get(p.name)) ?? ranks.set(rank.get(p.name), []).get(rank.get(p.name))).push(p);
  // a rank of many parts wraps into columns of at most COLUMN, so the sky stays wide rather than tall
  let x = 0;
  const columns = [];
  for (const r of [...ranks.keys()].sort((a, b) => a - b)) {
    const list = ranks.get(r);
    const cols = Math.ceil(list.length / COLUMN); const per = Math.ceil(list.length / cols);
    for (let c = 0; c < cols; c++) columns.push({ x: x + c * RANK * 1.05, list: list.slice(c * per, (c + 1) * per) });
    x += (cols - 1) * RANK * 1.05 + RANK;
  }
  const mid = (x - RANK) / 2;
  for (const col of columns)
    col.list.forEach((p, i) => pos.set(p.name, { x: col.x - mid, y: (i - (col.list.length - 1) / 2) * ROW, r: STAR[p.kind] ?? 24, part: p }));

  const ys = [...pos.values()].map((p) => p.y);
  const top = Math.min(0, ...ys) - ROW;
  const bottom = Math.max(0, ...ys) + ROW * 0.8;
  const monitors = parts.filter((p) => p.kind === 'monitor');
  // monitors in a row above what they watch, apart enough for their names
  const above = monitors.map((p) => { const watched = (p.watches ?? []).map((w) => pos.get(w)).filter(Boolean); return watched.length ? watched.reduce((s, w) => s + w.x, 0) / watched.length : 0; });
  const order = monitors.map((p, i) => i).sort((a, b) => above[a] - above[b]);
  const centre = above.length ? above.reduce((a, b) => a + b, 0) / above.length : 0;
  order.forEach((i, k) => pos.set(monitors[i].name, { x: centre + (k - (order.length - 1) / 2) * 560, y: top, r: STAR.monitor, part: monitors[i] }));

  const rest = parts.filter((p) => !pos.has(p.name));
  rest.forEach((p, i) => pos.set(p.name, { x: (i - (rest.length - 1) / 2) * 260, y: bottom, r: STAR[p.kind] ?? STAR.verify, part: p }));

  // A link sits between its ends, bent aside when two links join the same pair.
  const linkPos = new Map();
  const pairs = new Map();
  for (const l of links) {
    const b = pos.get(l.to);
    if (!b) continue;
    // from any part: the badge sits before its far end, joined only to it
    const a = pos.get(l.from) ?? { x: b.x - RANK * 0.45, y: b.y - ROW * 0.3 };
    if (!pos.has(l.from)) l.from = undefined;
    const key = [l.from, l.to].sort().join('|');
    const n = pairs.get(key) ?? 0; pairs.set(key, n + 1);
    const dx = b.x - a.x; const dy = b.y - a.y; const len = Math.hypot(dx, dy) || 1;
    const bend = n * 70 * (n % 2 ? 1 : -1);
    // just before its far end, so a sender's many links fan out around their targets, not over each other
    const k = l.from ? Math.min(0.5, (b.r + 130) / len) : 1;
    linkPos.set(l.id, { x: b.x + (a.x - b.x) * k - (dy / len) * bend, y: b.y + (a.y - b.y) * k + (dx / len) * bend, from: l.from, to: l.to });
  }

  const all = [...pos.values()];
  const bounds = {
    x0: Math.min(...all.map((p) => p.x)) - ORBIT - 60, x1: Math.max(...all.map((p) => p.x)) + ORBIT + 60,
    y0: Math.min(...all.map((p) => p.y)) - ORBIT - 60, y1: Math.max(...all.map((p) => p.y)) + ORBIT + 60,
  };
  return { parts: pos, links: linkPos, bounds };
}
