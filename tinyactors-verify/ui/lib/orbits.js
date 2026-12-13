// A chart's states as orbits, all the way down: an actor's top-level states
// are moons of its planet, a compound state's children are moons of that
// moon, and so on to the atomic states, the smallest bodies. A parallel
// state's regions are distinct orbits around the same body (the region is
// the ring, its states are on it); history states are small moons of their
// parent, marked by their icon like final states.
//
// The layout is in units of the planet's radius (1) and fixed per chart, so
// moons keep their places and a transition's path stays put as you zoom.

const hash = (text) => { let h = 2166136261; for (const c of String(text)) h = Math.imul(h ^ c.charCodeAt(0), 16777619); return (h >>> 0) / 4294967296; };
const RING = 2.15;   // a body's moons orbit at this many of its radii
const layouts = new WeakMap(); // model -> { bodies: [{ node, dx, dy, r, depth, region }], rings: [{ node, of, R, depth }] }

// A body's orbits in units of its radius: [{ region, R, moons, size }], each moon sized so that its own
// system (its extent, in units of its radius) fits between the body and its neighbours on the ring.
const plans = new WeakMap();
function plan(node) {
  if (plans.has(node)) return plans.get(node);
  const orbits = node.kind === 'parallel'
    ? node.children.map((region) => ({ region, moons: [...region.children, ...(region.history ?? [])] }))
    : [{ region: null, moons: [...node.children, ...(node.history ?? [])] }];
  let R = RING;
  const out = [];
  for (const o of orbits) {
    if (!o.moons.length && !o.region) continue;
    const n = Math.max(o.moons.length, 1);
    const ext = Math.max(1, ...o.moons.map(extent));
    // room: to the body's surface (or the inner ring), and half the gap to the next moon on the ring
    const inner = out.length ? out.at(-1).R + out.at(-1).size * out.at(-1).ext : 1;
    let size = Math.min(0.42, (R * Math.sin(Math.PI / Math.max(n, 2)) * 0.9) / ext);
    size = Math.min(size, ((R - inner) * 0.85) / ext);
    out.push({ ...o, R, size, ext });
    R += Math.max(1.15, size * ext * 2 + 0.25);
  }
  plans.set(node, out);
  return out;
}
// How far a body's system reaches, in units of its radius.
function extent(node) {
  const orbits = plan(node);
  if (!orbits.length) return 1;
  return Math.max(1, ...orbits.map((o) => o.R + o.size * o.ext));
}

export function orbitsOf(model) {
  if (layouts.has(model)) return layouts.get(model);
  const bodies = []; const rings = [];
  const place = (node, cx, cy, r, depth) => {
    for (const { region, R: ring, moons: list, size: unit } of plan(node)) {
      const R = ring * r;
      if (region) {
        rings.push({ node: region, of: node, dx: cx, dy: cy, R, depth });
        bodies.push({ node: region, dx: cx, dy: cy, r: 0, depth: depth + 1, region: true });
      }
      if (!list.length) continue;
      const n = list.length;
      const start = hash(node.id + (region?.id ?? '')) * Math.PI * 2;
      list.forEach((child, i) => {
        const a = start + (i / n) * Math.PI * 2;
        const x = cx + Math.cos(a) * R; const y = cy + Math.sin(a) * R;
        const own = (child.kind === 'history' ? 0.6 : 1) * unit * r;
        bodies.push({ node: child, dx: x, dy: y, r: own, depth: depth + (region ? 2 : 1) });
        place(child, x, y, own, depth + (region ? 2 : 1));
      });
    }
  };
  place(model.root, 0, 0, 1, 0);
  const entry = { bodies, rings, byID: new Map(bodies.map((b) => [b.node.id, b])) };
  layouts.set(model, entry);
  return entry;
}
