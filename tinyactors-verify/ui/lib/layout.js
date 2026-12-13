// Where each part of the world sits, in world units: the system as a person
// would draw it on a whiteboard. Each device is a place, its person beside its
// application and its own services smaller under them; the services the
// devices call stand between the devices and the server; what only the server
// uses stands on its far side; the people who act on the server stand above
// it. Parts that are one thing seen from several callers (`v:group`, the API
// each device has a token for) are one star, with one link per caller. A
// promise is small and sits by what it watches; Verify's own actors sit
// below. Deterministic: the same world gives the same sky.
export const STAR = { application: 34, processor: 26, driver: 24, monitor: 12, verify: 14 };
const DETAIL = 17; // a device's own service: zoom in to see it
export const PLANET = 12;
export const ORBIT = 96;
const RANK = 560;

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

// layout(store) -> { parts: star name -> { x, y, r, part }, of: part name -> its star, links, bounds }.
// A star's `part` is the part, or for a `v:group` a part of its own: { name, kind, meta, members }.
export function layout(store) {
  const all = [...store.parts.values()].filter((p) => p.kind !== 'link');
  const links = [...store.links.values()].map((l) => ({ ...l, from: senderOf(store, l) }));

  // one star per `v:group`
  const starOf = new Map(); // part name -> star part
  const groups = new Map();
  for (const p of all) {
    const g = p.meta?.['v:group'];
    if (!g) { starOf.set(p.name, p); continue; }
    if (!groups.has(g)) groups.set(g, { name: g, kind: p.kind, chart: p.chart, meta: { ...p.meta }, members: [] });
    groups.get(g).members.push(p.name);
    starOf.set(p.name, groups.get(g));
  }
  const stars = [...new Set(starOf.values())];
  const parts = new Map();
  const put = (star, x, y, r) => parts.set(star.name, { x, y, r, part: star });

  // places: a prefix several parts share (`phone.`), and a part named as one (the `stranger` of `stranger.gateway`)
  const prefix = (name) => (name.includes('.') ? name.slice(0, name.indexOf('.')) : '');
  const count = new Map();
  for (const s of stars) if (!s.members && prefix(s.name)) count.set(prefix(s.name), (count.get(prefix(s.name)) ?? 0) + 1);
  for (const s of stars) if (s.members) for (const m of s.members) if (prefix(m)) count.set(prefix(m), (count.get(prefix(m)) ?? 0) + 1);
  const placeOf = (s) => {
    if (s.members || s.kind === 'monitor' || s.kind === 'verify') return '';
    const p = prefix(s.name);
    if (p && count.get(p) >= 2) return p;
    if (!p && count.has(s.name) && s.kind === 'driver') return s.name;
    return '';
  };
  const places = [...new Set(stars.map(placeOf).filter(Boolean))];

  // a device: its person, its application, its own services in a row under them
  let y = 0;
  const blocks = places.map((place) => {
    const members = stars.filter((s) => placeOf(s) === place);
    const own = members.filter((s) => s.kind === 'processor');
    const height = own.length ? 900 : 420;
    const block = { place, members, own, y: y + height / 2 }; y += height; return block;
  });
  for (const b of blocks) {
    const y0 = b.y - y / 2 - (b.own.length ? 110 : 0);
    b.members.filter((s) => s.kind === 'driver').forEach((s, i) => put(s, -1950, y0 + i * 160, STAR.driver));
    b.members.filter((s) => s.kind === 'application').forEach((s, i) => put(s, -1500, y0 + i * 160, STAR.application));
    b.own.forEach((s, i) => put(s, -1640 + i * 250, y0 + 400, DETAIL));
  }

  // the server (the applications of no place), what the devices call before it, what it uses after it
  const shared = stars.filter((s) => !placeOf(s) && s.kind !== 'monitor' && s.kind !== 'verify');
  const hub = shared.filter((s) => s.kind === 'application');
  hub.forEach((s, i) => put(s, 0, (i - (hub.length - 1) / 2) * 420, STAR.application));
  const callers = (s) => links.filter((l) => (s.members ?? [s.name]).includes(l.to)).map((l) => l.from);
  const services = shared.filter((s) => s.kind === 'processor');
  const before = services.filter((s) => callers(s).some((c) => c && places.includes(placeOf(starOf.get(c) ?? { name: c }))));
  const after = services.filter((s) => !before.includes(s));
  const column = (list, x) => list.forEach((s, i) => put(s, x, (i - (list.length - 1) / 2) * 540, STAR.processor));
  column(before, -RANK * 1.25);
  column(after, RANK * 1.25);
  // the people who act on the server, above it
  const people = shared.filter((s) => s.kind === 'driver');
  const top = Math.min(-420, ...[...parts.values()].map((p) => p.y)) - 180;
  people.forEach((s, i) => put(s, (i - (people.length - 1) / 2) * 300, top, STAR.driver));

  // promises: small, beside what they watch, pushed apart from each other and from the stars
  const monitors = stars.filter((s) => s.kind === 'monitor');
  const placed = [...parts.values()];
  const spots = monitors.map((m) => {
    const watched = (m.watches ?? []).map((w) => parts.get(starOf.get(w)?.name)).filter(Boolean);
    const cx = watched.length ? watched.reduce((a, w) => a + w.x, 0) / watched.length : 0;
    const cy = watched.length ? Math.min(...watched.map((w) => w.y)) - 120 : top - 200;
    return { m, x: cx, y: cy };
  });
  for (let round = 0; round < 60; round++) {
    for (const a of spots) {
      for (const b of [...spots, ...placed]) {
        if (a === b) continue;
        const dx = a.x - b.x; const dy = a.y - b.y; const d = Math.hypot(dx, dy) || 1;
        const min = b.part ? b.r + 150 : 170;
        if (d < min) { const k = (min - d) / d / (b.part ? 1 : 2); a.x += dx * k + (d === 1 ? 1 : 0); a.y += dy * k; }
      }
    }
  }
  for (const s of spots) put(s.m, s.x, s.y, STAR.monitor);

  // Verify's own, in a quiet row below everything
  const rest = stars.filter((s) => !parts.has(s.name));
  const bottom = Math.max(0, ...[...parts.values()].map((p) => p.y)) + 420;
  rest.forEach((s, i) => put(s, (i - (rest.length - 1) / 2) * 260, bottom, STAR[s.kind] ?? STAR.verify));

  const of = new Map([...starOf].map(([name, star]) => [name, parts.get(star.name)]));
  for (const [name, p] of parts) of.set(name, p);

  // A link sits between its ends, bent aside when two links join the same pair.
  const linkPos = new Map();
  const pairs = new Map();
  for (const l of links) {
    const b = of.get(l.to);
    if (!b) continue;
    // from any part: the badge sits before its far end, joined only to it
    const a = of.get(l.from) ?? { x: b.x - RANK * 0.45, y: b.y - 150 };
    if (!of.has(l.from)) l.from = undefined;
    const key = [l.from, l.to].sort().join('|');
    const n = pairs.get(key) ?? 0; pairs.set(key, n + 1);
    const dx = b.x - a.x; const dy = b.y - a.y; const len = Math.hypot(dx, dy) || 1;
    const bend = n * 70 * (n % 2 ? 1 : -1);
    // just before its far end, so a sender's many links fan out around their targets, not over each other
    const k = l.from ? Math.min(0.5, (b.r + 130) / len) : 1;
    linkPos.set(l.id, { x: b.x + (a.x - b.x) * k - (dy / len) * bend, y: b.y + (a.y - b.y) * k + (dx / len) * bend, from: l.from, to: l.to });
  }

  const ps = [...parts.values()];
  const bounds = {
    x0: Math.min(...ps.map((p) => p.x)) - ORBIT - 60, x1: Math.max(...ps.map((p) => p.x)) + ORBIT + 60,
    y0: Math.min(...ps.map((p) => p.y)) - ORBIT - 60, y1: Math.max(...ps.map((p) => p.y)) + ORBIT + 60,
  };
  return { parts, of, links: linkPos, bounds };
}
