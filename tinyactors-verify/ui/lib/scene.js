// Where everything is on the canvas at one moment: the parts as stars, their
// actors as planets in orbit, a link's actor on its link, and, zoomed in on
// one actor, its states as moons with their child states inside them, one
// level more for every step of zoom.
import { chartModel } from './charts.js';
import { layout, ORBIT, PLANET } from './layout.js';

// The scales at which the picture goes a level lower.
export const LEVEL = { actors: 0.42, states: 2.4 };
export const levelOf = (s) => (s < LEVEL.actors ? 'systems' : s < LEVEL.states ? 'actors' : 'states');
const MOON_RING = 30; // world units from the planet's centre to its states
const SPIN = 0.00003; // radians per millisecond of an orbit

const hash = (text) => { let h = 2166136261; for (const c of String(text)) h = Math.imul(h ^ c.charCodeAt(0), 16777619); return (h >>> 0) / 4294967296; };

export class Scene {
  pos = new Map(); // actor id -> { x, y, r, actor }
  states = []; // [{ node, x, y, r, depth, active, actor }] of the focused actor
  constructor(store) { this.store = store; this.relayout(); }
  relayout() { this.layout = layout(this.store); }
  anchor(group) { return this.layout.parts.get(group) ?? this.layout.links.get(group); }

  frame(now) {
    const groups = new Map();
    for (const a of this.store.actors.values()) {
      if (a.ended !== undefined && now - (a.endedShown ?? now) > 3000) continue;
      (groups.get(a.group) ?? groups.set(a.group, []).get(a.group)).push(a);
    }
    this.pos.clear();
    for (const [group, members] of groups) {
      const anchor = this.anchor(group);
      if (!anchor) continue;
      members.sort((a, b) => String(a.id).localeCompare(String(b.id), undefined, { numeric: true }));
      const onLink = this.store.links.has(group);
      members.forEach((actor, i) => {
        if (onLink && members.length === 1) return this.pos.set(actor.id, { x: anchor.x, y: anchor.y, r: PLANET * 0.8, actor, onLink });
        const ring = onLink ? 22 : ORBIT + (i % 2) * 26;
        const angle = (i / members.length) * Math.PI * 2 + hash(group) * 6.28 + (onLink ? 0 : now * SPIN * (1 + hash(actor.id) * 0.4));
        this.pos.set(actor.id, { x: anchor.x + Math.cos(angle) * ring, y: anchor.y + Math.sin(angle) * ring * 0.82, r: onLink ? PLANET * 0.7 : PLANET, actor, onLink });
      });
    }
  }

  // The states of one actor, nested as far as the scale shows them (minimum px for a circle).
  statesOf(actorID, scale, onReady) {
    this.states = [];
    const p = this.pos.get(actorID);
    if (!p) return this.states;
    const model = chartModel(this.store, p.actor.chart, onReady);
    if (!model) return this.states;
    const active = new Set(p.actor.shown ?? p.actor.configuration ?? []);
    const kids = (node) => node.children.filter((c) => c.kind !== 'history');
    const top = kids(model.root);
    const n = top.length;
    const moon = Math.min(11, (MOON_RING * Math.sin(Math.PI / Math.max(n, 2))) * 0.82);
    const visit = (node, x, y, r, depth) => {
      this.states.push({ node, x, y, r, depth, active: active.has(node.id), actor: p.actor });
      const children = kids(node);
      if (!children.length || r * scale < 36) return;
      if (children.length === 1) return visit(children[0], x, y, r * 0.62, depth + 1);
      const sin = Math.sin(Math.PI / children.length);
      const c = Math.min(r * 0.46, ((r * sin) / (1 + sin)) * 0.94);
      const d = r - c * 1.12;
      children.forEach((child, i) => {
        const a = (i / children.length) * Math.PI * 2 - Math.PI / 2;
        visit(child, x + Math.cos(a) * d, y + Math.sin(a) * d, c, depth + 1);
      });
    };
    top.forEach((node, i) => {
      const a = (i / n) * Math.PI * 2 - Math.PI / 2;
      visit(node, p.x + Math.cos(a) * MOON_RING, p.y + Math.sin(a) * MOON_RING, moon, 1);
    });
    return this.states;
  }
}
