// Where each part of the world sits, in world units: stars by rank along the
// links (drivers first, then what they reach), monitors above what they
// watch, Verify's own actors below. Deterministic: the same world gives the
// same sky.
export const STAR = { application: 34, processor: 28, driver: 22, monitor: 20, verify: 16 };
export const PLANET = 12;
export const ORBIT = 96;
const RANK = 560;
const ROW = 360;

export function layout(store) {
  const parts = [...store.parts.values()].filter((p) => p.kind !== 'link');
  const links = [...store.links.values()];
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
  const maxRank = Math.max(0, ...ranks.keys());
  for (const [r, list] of ranks)
    list.forEach((p, i) => pos.set(p.name, { x: (r - maxRank / 2) * RANK, y: (i - (list.length - 1) / 2) * ROW, r: STAR[p.kind] ?? 24, part: p }));

  const ys = [...pos.values()].map((p) => p.y);
  const top = Math.min(0, ...ys) - ROW;
  const bottom = Math.max(0, ...ys) + ROW * 0.8;
  const monitors = parts.filter((p) => p.kind === 'monitor');
  monitors.forEach((p, i) => {
    const watched = (p.watches ?? []).map((w) => pos.get(w)).filter(Boolean);
    const x = watched.length ? watched.reduce((s, w) => s + w.x, 0) / watched.length : 0;
    pos.set(p.name, { x: x + i * 90, y: top, r: STAR.monitor, part: p });
  });
  const rest = parts.filter((p) => !pos.has(p.name));
  rest.forEach((p, i) => pos.set(p.name, { x: (i - (rest.length - 1) / 2) * 260, y: bottom, r: STAR[p.kind] ?? STAR.verify, part: p }));

  // A link sits between its ends, bent aside when two links join the same pair.
  const linkPos = new Map();
  const pairs = new Map();
  for (const l of links) {
    const a = pos.get(l.from); const b = pos.get(l.to);
    if (!a || !b) continue;
    const key = [l.from, l.to].sort().join('|');
    const n = pairs.get(key) ?? 0; pairs.set(key, n + 1);
    const dx = b.x - a.x; const dy = b.y - a.y; const len = Math.hypot(dx, dy) || 1;
    const bend = n * 70 * (n % 2 ? 1 : -1);
    linkPos.set(l.id, { x: (a.x + b.x) / 2 - (dy / len) * bend, y: (a.y + b.y) / 2 + (dx / len) * bend, from: l.from, to: l.to });
  }

  const all = [...pos.values()];
  const bounds = {
    x0: Math.min(...all.map((p) => p.x)) - ORBIT - 60, x1: Math.max(...all.map((p) => p.x)) + ORBIT + 60,
    y0: Math.min(...all.map((p) => p.y)) - ORBIT - 60, y1: Math.max(...all.map((p) => p.y)) + ORBIT + 60,
  };
  return { parts: pos, links: linkPos, bounds };
}
