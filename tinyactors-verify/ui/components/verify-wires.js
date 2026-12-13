import { CONDITION } from '../lib/colors.js';
import { ORBIT } from '../lib/layout.js';

// <verify-wires>: what connects the bodies, under them: each link as a line
// through its badge, drawn in its condition's colour and pattern (it breaks
// when the link is down); orbits; a spawned actor's tether to its parent;
// a finding's path, as the server computed it; the places of an
// application (a ring per prefix of its actors' names, named); and each
// shown actor's orbits and transitions between its moons.
class VerifyWires extends HTMLElement {
  connectedCallback() {
    this.canvas = document.createElement('canvas');
    this.append(this.canvas);
    this.ctx = this.canvas.getContext('2d');
  }

  render(view) {
    const { camera, scene, store, now, dpr, level, path } = view;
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
        if (!(p.part.members ?? [p.part.name]).some((m) => view.populated.has(m)) || p.part.kind === 'verify') continue;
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
      const a = at && scene.layout.of.get(at.from); const b = scene.layout.of.get(link.to);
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

    // an application's places: the ring of its `phone.` actors, named `phone`
    for (const g of scene.places ?? []) {
      const [x, y] = S(g);
      const R = g.R * camera.s;
      if (R < 30) continue;
      ctx.save();
      ctx.strokeStyle = 'rgba(160,180,255,0.16)'; ctx.setLineDash([1.5, 5]); ctx.lineWidth = 1.2;
      ctx.beginPath(); ctx.ellipse(x, y, R, R * 0.82, 0, 0, Math.PI * 2); ctx.stroke();
      ctx.font = `600 ${Math.min(13, Math.max(10, R * 0.07))}px system-ui, sans-serif`;
      ctx.textAlign = 'center'; ctx.textBaseline = 'bottom';
      ctx.fillStyle = `rgba(190,200,255,${Math.min(0.75, (R - 30) / 60)})`;
      ctx.fillText(g.place, x, y - R * 0.82 - 4);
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
        if (path.told && !path.told.steps.has(id)) continue; // the story has not got there yet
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

    this.#moons(view);
  }

  // Each actor whose moons show: its orbits (a parallel state's regions as dashed rings, named), and its
  // transitions as paths between the moons they join, at whatever depth; a path lights for a moment when
  // a step takes it, and the event's name travels along it. A moon too small to show stands in for by
  // the nearest bigger one that contains it.
  #moons({ camera, moons, fired, now, hover }) {
    const { ctx } = this;
    ctx.save();
    ctx.lineCap = 'round';
    for (const { actor, planet, states, shown, labelAt } of moons) {
      const [px, py] = camera.toScreen(planet.x, planet.y);
      const pr = planet.r * camera.s;
      const at = (node) => { for (let n = node; n; n = n.parent) { if (shown.has(n.id)) return shown.get(n.id); if (n.kind === 'scxml') return { x: px, y: py, r: pr }; } return undefined; };
      // orbits: every body's moons on a faint ring, a region's ring dashed and named
      ctx.lineWidth = 1;
      for (const { b, x, y, r } of [{ b: { node: states.model.root }, x: px, y: py, r: pr }, ...shown.values()]) {
        if (!b.node.children.length || b.node.kind === 'parallel' || r < 10) continue;
        ctx.strokeStyle = `rgba(170,185,255,${0.1 * Math.min(1, r / 30)})`;
        ctx.setLineDash([]);
        ctx.beginPath(); ctx.arc(x, y, r * 2.15, 0, Math.PI * 2); ctx.stroke();
      }
      for (const g of states.rings) {
        const R = g.R * camera.s;
        if (R < 14) continue;
        const [x, y] = camera.toScreen(g.x, g.y);
        const active = new Set(actor.shown ?? actor.configuration ?? []).has(g.node.id);
        ctx.strokeStyle = active ? 'rgba(255,220,150,0.4)' : 'rgba(170,185,255,0.22)';
        ctx.setLineDash([5, 6]);
        ctx.beginPath(); ctx.arc(x, y, R, 0, Math.PI * 2); ctx.stroke();
        const alpha = labelAt(R * 0.3);
        if (alpha > 0.02) {
          const size = Math.min(13, Math.max(9, R * 0.06));
          ctx.setLineDash([]);
          ctx.font = `600 ${size}px ui-monospace, "SF Mono", Menlo, monospace`;
          ctx.textAlign = 'center'; ctx.textBaseline = 'bottom';
          ctx.fillStyle = active ? `rgba(255,226,163,${alpha})` : `rgba(180,190,230,${alpha * 0.8})`;
          ctx.fillText(g.node.id, x, y - R - 3);
        }
      }
      ctx.setLineDash([]);
      // transitions
      for (const node of states.model.byId?.values?.() ?? []) {
        for (const t of node.transitions ?? []) {
          const from = at(t.source);
          if (!from) continue;
          const events = t.events.join(' ');
          const firedAt = fired.get(`${actor.id}|${t.source.id}|${events}`);
          const age = firedAt === undefined ? Infinity : now - firedAt;
          const lit = Math.max(0, 1 - age / 1800);
          for (const target of t.targets.length ? t.targets : [t.source]) {
            const to = at(target);
            if (!to || (from === to && target !== t.source)) continue;
            const small = Math.min(from.r, to.r);
            if (small < 3 && !lit) continue;
            let x0 = from.x; let y0 = from.y; let x1 = to.x; let y1 = to.y; let cx; let cy;
            if (from === to) { // a self transition: a loop above the moon
              const r = Math.max(8, from.r); cx = from.x; cy = from.y - r * 2.6; x0 = from.x - r * 0.6; y0 = from.y - r * 0.8; x1 = from.x + r * 0.6; y1 = y0;
            } else {
              const dx = x1 - x0; const dy = y1 - y0; const len = Math.hypot(dx, dy) || 1;
              x0 += (dx / len) * from.r; y0 += (dy / len) * from.r; x1 -= (dx / len) * (to.r + 3); y1 -= (dy / len) * (to.r + 3);
              cx = (x0 + x1) / 2 - (dy / len) * len * 0.18; cy = (y0 + y1) / 2 + (dx / len) * len * 0.18;
              // around the body both orbit, never through it: the curve's middle stays clear of its surface
              const ancestors = new Set(); for (let n = t.source.parent; n; n = n.parent) ancestors.add(n);
              let common = target.parent; while (common && !ancestors.has(common)) common = common.parent;
              let body; for (let n = common; n && !(body?.r > 0); n = n.parent) body = at(n);
              if (body?.r > 0) {
                const mx = (x0 + x1) / 2; const my = (y0 + y1) / 2;
                const flip = Math.hypot(mx * 2 - cx - body.x, my * 2 - cy - body.y) > Math.hypot(cx - body.x, cy - body.y);
                if (flip) { cx = mx * 2 - cx; cy = my * 2 - cy; }
                const ax = (mx + cx) / 2 - body.x; const ay = (my + cy) / 2 - body.y; const d = Math.hypot(ax, ay) || 1;
                const clear = body.r * 1.6 + 14; // past its halo, and room for the name
                if (d < clear) { cx = 2 * (body.x + (ax / d) * clear) - mx; cy = 2 * (body.y + (ay / d) * clear) - my; }
              }
            }
            const base = Math.min(0.5, 0.12 + small / 60);
            ctx.strokeStyle = lit > 0 ? `rgba(255,214,120,${0.4 + 0.6 * lit})` : `rgba(170,185,255,${base})`;
            ctx.lineWidth = 1.2 + 2.4 * lit;
            ctx.shadowColor = '#ffd479'; ctx.shadowBlur = 14 * lit;
            ctx.beginPath(); ctx.moveTo(x0, y0); ctx.quadraticCurveTo(cx, cy, x1, y1); ctx.stroke();
            ctx.shadowBlur = 0;
            // the arrowhead
            const a = Math.atan2(y1 - cy, x1 - cx); const hl = Math.max(5, Math.min(10, small * 0.5));
            ctx.fillStyle = ctx.strokeStyle;
            ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x1 - hl * Math.cos(a - 0.45), y1 - hl * Math.sin(a - 0.45)); ctx.lineTo(x1 - hl * Math.cos(a + 0.45), y1 - hl * Math.sin(a + 0.45)); ctx.fill();
            // the event's name: still at the middle when it reads, travelling with a light while the step is new
            const q = (u) => [(1 - u) * (1 - u) * x0 + 2 * (1 - u) * u * cx + u * u * x1, (1 - u) * (1 - u) * y0 + 2 * (1 - u) * u * cy + u * u * y1];
            const travel = age < 1100 ? age / 1100 : undefined;
            if (travel !== undefined) {
              const [lx, ly] = q(travel);
              const g = ctx.createRadialGradient(lx, ly, 0, lx, ly, 12);
              g.addColorStop(0, '#ffffff'); g.addColorStop(0.3, '#ffd479'); g.addColorStop(1, 'transparent');
              ctx.fillStyle = g; ctx.beginPath(); ctx.arc(lx, ly, 12, 0, Math.PI * 2); ctx.fill();
            }
            // the event's name only while the transition is lit, or the pointer is on it
            const hovered = hover && Math.hypot(hover.x - (x0 + x1 + 2 * cx) / 4, hover.y - (y0 + y1 + 2 * cy) / 4) < Math.max(18, Math.hypot(x1 - x0, y1 - y0) / 4);
            const nameAlpha = lit > 0 ? 1 : hovered ? 0.95 : 0;
            if (events && nameAlpha > 0.03) {
              const [lx, ly] = q(travel ?? 0.5);
              const size = Math.max(9, Math.min(13, small * 0.5 + (lit > 0 ? 3 : 0)));
              ctx.font = `${size}px ui-monospace, "SF Mono", Menlo, monospace`;
              ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
              const w = ctx.measureText(events).width + size * 0.8;
              ctx.globalAlpha = nameAlpha;
              ctx.fillStyle = lit > 0 ? 'rgba(58,46,16,0.92)' : 'rgba(10,12,28,0.8)';
              ctx.beginPath(); ctx.roundRect(lx - w / 2, ly - size * 0.75 - (travel !== undefined ? 14 : 0), w, size * 1.5, size * 0.4); ctx.fill();
              ctx.fillStyle = lit > 0 ? '#ffe2a3' : /^error\.|\.error$/.test(events) ? '#ff8a84' : '#c9cfee';
              ctx.fillText(events, lx, ly + 0.5 - (travel !== undefined ? 14 : 0));
              ctx.globalAlpha = 1;
            }
          }
        }
      }
    }
    ctx.restore();
  }
}
customElements.define('verify-wires', VerifyWires);
