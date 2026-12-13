import { CONDITION } from '../lib/colors.js';
import { ORBIT } from '../lib/layout.js';

// <verify-wires>: what connects the bodies, under them: each link as a line
// through its badge, drawn in its condition's colour and pattern (it breaks
// when the link is down); orbits; a spawned actor's tether to its parent;
// a finding's path, as the server computed it; and the transitions of the
// chart in focus.
class VerifyWires extends HTMLElement {
  connectedCallback() {
    this.canvas = document.createElement('canvas');
    this.append(this.canvas);
    this.ctx = this.canvas.getContext('2d');
  }

  render(view) {
    const { camera, scene, store, now, dpr, level, chart, open, path } = view;
    const { ctx, canvas } = this;
    const w = Math.round(camera.w * dpr); const h = Math.round(camera.h * dpr);
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, camera.w, camera.h);
    const S = (p) => camera.toScreen(p.x, p.y);

    // orbits, from the level of actors on
    if (level === 'actors') {
      ctx.lineWidth = 1;
      for (const p of scene.layout.parts.values()) {
        if (!view.populated.has(p.part.name) || p.part.kind === 'verify') continue;
        const [x, y] = S(p);
        ctx.strokeStyle = 'rgba(160,180,255,0.07)';
        for (const ring of [ORBIT, ORBIT + 26]) {
          ctx.beginPath(); ctx.ellipse(x, y, ring * camera.s, ring * 0.82 * camera.s, 0, 0, Math.PI * 2); ctx.stroke();
        }
      }
    }

    // links
    for (const link of store.links.values()) {
      const at = scene.layout.links.get(link.id);
      const a = at && scene.layout.parts.get(at.from); const b = scene.layout.parts.get(link.to);
      if (!at || !b) continue;
      const c = CONDITION[link.condition] ?? CONDITION.up;
      const [bx, by] = S(b); const [mx, my] = S(at);
      const rb = b.r * camera.s + 6;
      ctx.save();
      ctx.strokeStyle = c.color;
      ctx.lineWidth = Math.max(1.2, Math.min(3, camera.s * 2.4));
      ctx.globalAlpha = link.condition === 'up' ? 0.35 : 0.8;
      ctx.lineCap = 'round';
      const dash = { up: [2, 9], down: [10, 8], slow: [1.5, 7], failing: [12, 5, 2, 5], lossy: [6, 6], duplicating: [], reordering: [3, 4, 9, 4] }[link.condition] ?? [];
      ctx.setLineDash(dash);
      ctx.lineDashOffset = link.condition === 'down' ? 0 : -(now / (link.condition === 'slow' ? 220 : 45)) % 1000;
      const half = (x0, y0, r0, x1, y1, gap) => {
        // from a body's rim to the badge, stopping short of it by `gap`
        const dx = x1 - x0; const dy = y1 - y0; const len = Math.hypot(dx, dy) || 1;
        ctx.beginPath(); ctx.moveTo(x0 + (dx / len) * r0, y0 + (dy / len) * r0); ctx.lineTo(x1 - (dx / len) * gap, y1 - (dy / len) * gap); ctx.stroke();
        if (link.condition === 'duplicating') {
          const nx = (-dy / len) * 3; const ny = (dx / len) * 3;
          ctx.beginPath(); ctx.moveTo(x0 + (dx / len) * r0 + nx, y0 + (dy / len) * r0 + ny); ctx.lineTo(x1 - (dx / len) * gap + nx, y1 - (dy / len) * gap + ny); ctx.stroke();
        }
      };
      const gap = link.condition === 'down' ? 34 : 14;
      if (a) { const [ax, ay] = S(a); half(ax, ay, a.r * camera.s + 6, mx, my, gap); } // a link from any part has no near end
      half(bx, by, rb, mx, my, gap);
      ctx.restore();
    }

    // tethers to a parent
    ctx.setLineDash([2, 4]);
    ctx.strokeStyle = 'rgba(200,210,255,0.18)';
    ctx.lineWidth = 1;
    for (const p of scene.pos.values()) {
      const parent = p.actor.parent && scene.pos.get(p.actor.parent);
      if (!parent) continue;
      const [x0, y0] = S(parent); const [x1, y1] = S(p);
      ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke();
    }
    ctx.setLineDash([]);

    // a finding's path: each step's cause to it, gold, across actors and links. Verify's own actors
    // (the episode passing an observation on to a monitor) are passed through, not drawn.
    if (path) {
      ctx.save();
      ctx.lineCap = 'round';
      const world = (s) => { while (s && scene.pos.get(s.actor)?.runtime) s = s.cause && store.steps.get(s.cause); return s; };
      for (const id of path.steps) {
        const step = store.steps.get(id);
        if (!step || scene.pos.get(step.actor)?.runtime) continue;
        const cause = step.cause && world(store.steps.get(step.cause));
        if (!cause || cause.actor === step.actor) continue;
        const a = scene.pos.get(cause.actor); const b = scene.pos.get(step.actor);
        if (!a || !b) continue;
        const [x0, y0] = S(a); const [x1, y1] = S(b);
        const mx = (x0 + x1) / 2 - (y1 - y0) * 0.16; const my = (y0 + y1) / 2 + (x1 - x0) * 0.16;
        ctx.strokeStyle = 'rgba(255,214,120,0.85)'; ctx.lineWidth = 2.5; ctx.shadowColor = '#ffd479'; ctx.shadowBlur = 10;
        ctx.setLineDash([]);
        ctx.beginPath(); ctx.moveTo(x0, y0); ctx.quadraticCurveTo(mx, my, x1, y1); ctx.stroke();
        // its direction: a dot travels from the cause
        const t = ((now / 1400) + (id.charCodeAt(0) % 10) / 10) % 1;
        const px = (1 - t) * (1 - t) * x0 + 2 * (1 - t) * t * mx + t * t * x1; const py = (1 - t) * (1 - t) * y0 + 2 * (1 - t) * t * my + t * t * y1;
        ctx.fillStyle = '#fff3c4'; ctx.beginPath(); ctx.arc(px, py, 3, 0, Math.PI * 2); ctx.fill();
      }
      ctx.restore();
    }

    if (chart && open > 0) this.#chart(view);
  }

  // The chart in focus: its transitions as the paths layoutChart routed, lit for a moment when a step takes them,
  // with a light travelling along; the event names once they read; the initial markers.
  #chart({ camera, chart, open, fired, now }) {
    const { ctx } = this;
    const S = (p) => camera.toScreen(p.x, p.y);
    const font = chart.edgeFont * camera.s;
    const nameAlpha = Math.min(1, Math.max(0, (font - 6) / 3.5)) * open;
    ctx.save();
    ctx.globalAlpha = open;
    ctx.lineJoin = 'round'; ctx.lineCap = 'round';
    for (const e of chart.edges) {
      const at = fired.get(`${chart.actor.id}|${e.key}`);
      const age = at === undefined ? Infinity : now - at;
      const lit = Math.max(0, 1 - age / 1600);
      const pts = e.points.map(S);
      ctx.strokeStyle = lit > 0 ? `rgba(255,214,120,${0.45 + 0.55 * lit})` : 'rgba(170,185,255,0.45)';
      ctx.lineWidth = 1.4 + 2.2 * lit;
      ctx.shadowColor = '#ffd479'; ctx.shadowBlur = 14 * lit;
      ctx.beginPath(); pts.forEach(([x, y], i) => (i ? ctx.lineTo(x, y) : ctx.moveTo(x, y))); ctx.stroke();
      // the arrowhead at the target
      const [x1, y1] = pts.at(-1); const [x0, y0] = pts.at(-2) ?? pts[0];
      const a = Math.atan2(y1 - y0, x1 - x0); const hl = Math.max(5, Math.min(10, camera.s * chart.k * 8));
      ctx.fillStyle = ctx.strokeStyle;
      ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x1 - hl * Math.cos(a - 0.4), y1 - hl * Math.sin(a - 0.4)); ctx.lineTo(x1 - hl * Math.cos(a + 0.4), y1 - hl * Math.sin(a + 0.4)); ctx.fill();
      ctx.shadowBlur = 0;
      // a light runs along a transition just taken
      if (age < 700) {
        const total = pts.reduce((sum, p, i) => sum + (i ? Math.hypot(p[0] - pts[i - 1][0], p[1] - pts[i - 1][1]) : 0), 0);
        let d = (age / 700) * total;
        for (let i = 1; i < pts.length; i++) {
          const len = Math.hypot(pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1]);
          if (d <= len) {
            const u = len ? d / len : 0;
            const x = pts[i - 1][0] + (pts[i][0] - pts[i - 1][0]) * u; const y = pts[i - 1][1] + (pts[i][1] - pts[i - 1][1]) * u;
            const g = ctx.createRadialGradient(x, y, 0, x, y, 12);
            g.addColorStop(0, '#ffffff'); g.addColorStop(0.3, '#ffd479'); g.addColorStop(1, 'transparent');
            ctx.fillStyle = g; ctx.beginPath(); ctx.arc(x, y, 12, 0, Math.PI * 2); ctx.fill();
            break;
          }
          d -= len;
        }
      }
      // the event's name, from the chart
      const text = e.transition.events.join(' ');
      if (text && e.labelAt && nameAlpha > 0.02) {
        const [lx, ly] = S(e.labelAt);
        const size = Math.min(font, 15);
        ctx.font = `${size}px ui-monospace, "SF Mono", Menlo, monospace`;
        ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
        const w = ctx.measureText(text).width + size * 0.8;
        ctx.globalAlpha = nameAlpha;
        ctx.fillStyle = lit > 0 ? 'rgba(58,46,16,0.92)' : 'rgba(10,12,28,0.85)';
        ctx.beginPath(); ctx.roundRect(lx - w / 2, ly - size * 0.75, w, size * 1.5, size * 0.4); ctx.fill();
        ctx.fillStyle = lit > 0 ? '#ffe2a3' : /^error\.|\.error$/.test(text) ? '#ff8a84' : '#c9cfee';
        ctx.fillText(text, lx, ly + 0.5);
        ctx.globalAlpha = open;
      }
    }
    // initial markers: a dot and an arrow into the initial state
    ctx.strokeStyle = 'rgba(220,226,255,0.7)'; ctx.fillStyle = 'rgba(220,226,255,0.85)'; ctx.lineWidth = 1.4;
    for (const m of chart.initials) {
      const pts = m.points.map(S);
      ctx.beginPath(); pts.forEach(([x, y], i) => (i ? ctx.lineTo(x, y) : ctx.moveTo(x, y))); ctx.stroke();
      const [x, y] = S(m.at);
      ctx.beginPath(); ctx.arc(x, y, Math.max(2.5, chart.k * camera.s * 4), 0, Math.PI * 2); ctx.fill();
    }
    ctx.restore();
  }
}
customElements.define('verify-wires', VerifyWires);
