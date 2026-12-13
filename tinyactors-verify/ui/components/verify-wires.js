import { CONDITION } from '../lib/colors.js';
import { ORBIT } from '../lib/layout.js';

// <verify-wires>: what connects the bodies, under them: each link as a line
// through its badge, drawn in its condition's colour and pattern (it breaks
// when the link is down); orbits; a spawned actor's tether to its parent;
// and the causal chain that led to the selected actor's last step.
class VerifyWires extends HTMLElement {
  connectedCallback() {
    this.canvas = document.createElement('canvas');
    this.append(this.canvas);
    this.ctx = this.canvas.getContext('2d');
  }

  render(view) {
    const { camera, scene, store, now, dpr, level, selected } = view;
    const { ctx, canvas } = this;
    const w = Math.round(camera.w * dpr); const h = Math.round(camera.h * dpr);
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, camera.w, camera.h);
    const S = (p) => camera.toScreen(p.x, p.y);

    // orbits, from the level of actors on
    if (level !== 'systems') {
      ctx.lineWidth = 1;
      for (const p of scene.layout.parts.values()) {
        if (!view.populated.has(p.part.name)) continue;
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
      const a = scene.layout.parts.get(link.from); const b = scene.layout.parts.get(link.to);
      if (!at || !a || !b) continue;
      const c = CONDITION[link.condition] ?? CONDITION.up;
      const [ax, ay] = S(a); const [bx, by] = S(b); const [mx, my] = S(at);
      const ra = a.r * camera.s + 6; const rb = b.r * camera.s + 6;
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
      half(ax, ay, ra, mx, my, gap);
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

    // the causal chain to the selected actor's last step
    const actor = selected && store.actors.get(selected);
    if (actor?.last && level !== 'states') {
      const chain = store.causes(actor.last, 8).map((s) => scene.pos.get(s.actor)).filter(Boolean);
      for (let i = 0; i + 1 < chain.length; i++) {
        const [x0, y0] = S(chain[i]); const [x1, y1] = S(chain[i + 1]);
        if (Math.hypot(x1 - x0, y1 - y0) < 2) continue;
        const k = 1 - i / chain.length;
        ctx.strokeStyle = `rgba(255,236,170,${0.55 * k})`;
        ctx.lineWidth = 1 + 2 * k;
        const mx = (x0 + x1) / 2 - (y1 - y0) * 0.18; const my = (y0 + y1) / 2 + (x1 - x0) * 0.18;
        ctx.beginPath(); ctx.moveTo(x1, y1); ctx.quadraticCurveTo(mx, my, x0, y0); ctx.stroke();
      }
    }
  }
}
customElements.define('verify-wires', VerifyWires);
