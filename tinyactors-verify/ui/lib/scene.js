// Where everything is on the canvas at one moment: the parts as stars, their
// actors as planets in orbit, a link's actor on its link, and, zoomed in on
// one actor, its chart: every state a box, every transition a path, laid out
// by scxmljs's layoutChart and placed on the canvas where the planet is, so
// the planet opens into its root box.
import { layoutChart } from '@tinyactors/scxmljs/view';
import { chartModel } from './charts.js';
import { layout, ORBIT, PLANET } from './layout.js';

export const CHART = 170; // world units the larger side of a chart takes on the canvas
const SPIN = 0.00003; // radians per millisecond of an orbit
const FONT = 12; // layout units of a state's name
const EDGE_FONT = 11; // layout units of an event name on a transition

const hash = (text) => { let h = 2166136261; for (const c of String(text)) h = Math.imul(h ^ c.charCodeAt(0), 16777619); return (h >>> 0) / 4294967296; };
const textWidth = (text, font) => String(text).length * font * 0.6;
export const eventsOf = (t) => t.events.join(' ');

const layouts = new Map(); // chart name -> { layout, k, w, h } | null

export class Scene {
  pos = new Map(); // actor id -> { x, y, r, actor, onLink, runtime }
  constructor(store) { this.store = store; this.relayout(); }
  relayout() { this.layout = layout(this.store); layouts.clear(); }
  anchor(group) { return group?.startsWith('link:') ? this.layout.links.get(group.slice(5)) : this.layout.parts.get(group); }

  // The level the camera shows: systems near the whole world's fit, states once
  // the focused chart would fill a good part of the screen, actors between.
  levelOf(camera) {
    if (camera.s * CHART >= 0.42 * Math.min(camera.w, camera.h)) return 'states';
    return camera.s < (camera.fitScale ?? 0.5) * 1.35 ? 'systems' : 'actors';
  }
  // The scale at which a chart fills the screen.
  // The scale at which an actor's chart fills the screen, or, on a narrow one, at which its names read (then you pan).
  chartScale(camera, actorID) {
    const fit = Math.min(camera.w * 0.88, (camera.h - 150) * 0.9) / CHART;
    const c = actorID && this.pos.get(actorID) && this.chartLayout(this.pos.get(actorID).actor.chart);
    return c ? Math.max(fit, 10.5 / (EDGE_FONT * c.k)) : fit;
  }

  frame(now) {
    const groups = new Map();
    for (const a of this.store.actors.values()) (groups.get(a.group) ?? groups.set(a.group, []).get(a.group)).push(a);
    this.pos.clear();
    for (const [group, members] of groups) {
      const anchor = this.anchor(group);
      if (!anchor) continue;
      members.sort((a, b) => String(a.id).localeCompare(String(b.id), undefined, { numeric: true }));
      const onLink = group.startsWith('link:');
      const runtime = group === 'verify';
      members.forEach((actor, i) => {
        if (onLink && members.length === 1) return this.pos.set(actor.id, { x: anchor.x, y: anchor.y, r: PLANET * 0.8, actor, onLink });
        const ring = onLink ? 22 : (runtime ? ORBIT * 0.55 : ORBIT) + (i % 2) * 22;
        const angle = (i / members.length) * Math.PI * 2 + hash(group) * 6.28 + (onLink ? 0 : now * SPIN * (1 + hash(actor.id) * 0.4));
        this.pos.set(actor.id, { x: anchor.x + Math.cos(angle) * ring, y: anchor.y + Math.sin(angle) * ring * 0.82, r: runtime ? PLANET * 0.55 : onLink ? PLANET * 0.7 : PLANET, actor, onLink, runtime });
      });
    }
  }

  // A chart's layout in layout units, and the scale k to world units. Undefined until it compiled.
  chartLayout(chart, onReady) {
    if (layouts.has(chart)) return layouts.get(chart) ?? undefined;
    const model = chartModel(this.store, chart, onReady);
    if (!model) return undefined;
    let entry = null;
    try {
      const l = layoutChart(model.root, {
        direction: 'right',
        measure: (state, collapsed) => {
          const w = Math.max(48, textWidth(state.id, FONT) + 34);
          return state.children.length && !collapsed ? { w, h: 26 } : { w, h: 34 };
        },
        labelSize: (t) => ({ w: Math.max(14, textWidth(eventsOf(t), EDGE_FONT) + 10), h: 16 }),
      });
      entry = { layout: l, k: CHART / Math.max(l.width, l.height), w: l.width, h: l.height, model };
    } catch (error) { console.warn(`verify: no layout for ${chart}`, error); }
    layouts.set(chart, entry);
    return entry ?? undefined;
  }

  // The focused actor's chart in world units: { boxes, edges, initials, k, x0, y0 }.
  chartOf(actorID) {
    const p = this.pos.get(actorID);
    if (!p) return undefined;
    const c = this.chartLayout(p.actor.chart);
    if (!c) return undefined;
    const x0 = p.x - (c.w * c.k) / 2; const y0 = p.y - (c.h * c.k) / 2;
    const W = (pt) => ({ x: x0 + pt.x * c.k, y: y0 + pt.y * c.k });
    return {
      ...c, x0, y0, actor: p.actor,
      boxes: c.layout.boxes.map((b) => ({ ...b, x: x0 + b.rect.x * c.k, y: y0 + b.rect.y * c.k, w: b.rect.w * c.k, h: b.rect.h * c.k, header: b.header * c.k })),
      edges: c.layout.edges.map((e) => ({ ...e, points: e.points.map(W), labelAt: e.label && W({ x: e.label.x + e.label.w / 2, y: e.label.y + e.label.h / 2 }), key: `${e.transition.source.id}|${eventsOf(e.transition)}` })),
      initials: c.layout.initials.map((m) => ({ ...m, at: W(m.at), points: m.points.map(W) })),
      font: FONT * c.k, edgeFont: EDGE_FONT * c.k,
    };
  }
}
