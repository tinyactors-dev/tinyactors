// Where everything is on the canvas at one moment: the parts as stars, their
// actors as planets in orbit (an application's actors grouped by the prefix
// of their names, `phone.` and `desktop.`, each prefix a ring of its own), a
// link's actor on its link, and each actor's states as moons of its planet,
// down to the atomic states (orbits.js).
import { chartModel } from './charts.js';
import { layout, ORBIT, PLANET } from './layout.js';
import { orbitsOf } from './orbits.js';

const SPIN = 0.00003; // radians per millisecond of an orbit
const hash = (text) => { let h = 2166136261; for (const c of String(text)) h = Math.imul(h ^ c.charCodeAt(0), 16777619); return (h >>> 0) / 4294967296; };
// The place an application actor's name names: `phone` of `phone.login`, none without a dot.
export const placeOf = (name) => (name && name.includes('.') ? name.slice(0, name.indexOf('.')) : '');

export class Scene {
  pos = new Map(); // actor id -> { x, y, r, actor, onLink, runtime }
  constructor(store) { this.store = store; this.relayout(); }
  relayout() { this.layout = layout(this.store); }
  anchor(group) { return group?.startsWith('link:') ? this.layout.links.get(group.slice(5)) : this.layout.parts.get(group); }

  // The level the camera shows: systems near the whole world's fit, states once
  // a planet is big enough that its moons read, actors between.
  levelOf(camera) {
    if (PLANET * camera.s >= 34) return 'states';
    return camera.s < (camera.fitScale ?? 0.5) * 1.35 ? 'systems' : 'actors';
  }
  // The scale at which an actor's moons fill most of the screen.
  focusScale(camera) { return (0.4 * Math.min(camera.w, camera.h - 130)) / (PLANET * 3.4); }

  frame(now) {
    const groups = new Map();
    for (const a of this.store.actors.values()) (groups.get(a.group) ?? groups.set(a.group, []).get(a.group)).push(a);
    this.pos.clear();
    this.places = [];
    for (const [group, members] of groups) {
      const anchor = this.anchor(group);
      if (!anchor) continue;
      members.sort((a, b) => String(a.id).localeCompare(String(b.id), undefined, { numeric: true }));
      const onLink = group.startsWith('link:');
      const runtime = group === 'verify';
      // an application's places: one ring per prefix of its actors' names, the unprefixed innermost
      const application = this.store.parts.get(group)?.kind === 'application';
      const places = application ? [...new Set(members.map((a) => placeOf(a.name)))].sort() : [''];
      const rings = new Map(places.map((place, i) => [place, ORBIT + i * 46]));
      if (application) for (const [place, R] of rings) if (place) this.places.push({ group, place, x: anchor.x, y: anchor.y, R });
      const counts = new Map();
      members.forEach((actor) => {
        if (onLink && members.length === 1) return this.pos.set(actor.id, { x: anchor.x, y: anchor.y, r: PLANET * 0.8, actor, onLink });
        const place = application ? placeOf(actor.name) : '';
        const onRing = members.filter((m) => (application ? placeOf(m.name) : '') === place);
        const i = counts.get(place) ?? 0; counts.set(place, i + 1);
        const ring = onLink ? 22 : application ? rings.get(place) : (runtime ? ORBIT * 0.55 : ORBIT) + (i % 2) * 22;
        const angle = (i / onRing.length) * Math.PI * 2 + hash(group + place) * 6.28 + (onLink ? 0 : now * SPIN * (1 + hash(place || actor.id) * 0.4));
        this.pos.set(actor.id, { x: anchor.x + Math.cos(angle) * ring, y: anchor.y + Math.sin(angle) * ring * 0.82, r: runtime ? PLANET * 0.55 : onLink ? PLANET * 0.7 : PLANET, actor, onLink, runtime });
      });
    }
  }

  // An actor's states as moons in world units: [{ node, x, y, r, depth, region }], and its regions' rings.
  // Undefined until its chart compiled.
  statesOf(actorID) {
    const p = this.pos.get(actorID);
    const model = p && chartModel(this.store, p.actor.chart);
    if (!model) return undefined;
    const o = orbitsOf(model);
    const k = p.r;
    return {
      model, actor: p.actor,
      bodies: o.bodies.map((b) => ({ ...b, x: p.x + b.dx * k, y: p.y + b.dy * k, r: b.r * k })),
      rings: o.rings.map((g) => ({ ...g, x: p.x + g.dx * k, y: p.y + g.dy * k, R: g.R * k })),
    };
  }
}
