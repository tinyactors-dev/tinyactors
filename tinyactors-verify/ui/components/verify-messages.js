import { FAILURE, isFailure } from '../lib/colors.js';

// <verify-messages>: the messages in flight, over the bodies. A message
// leaves the actor whose step sent it and arrives as the step it causes, as
// a comet on a curve; a timer (a send to oneself) is an arc that closes
// around its actor; an answer a link loses bursts on that link.
//   add({ from, to, depart, arrive, name, step, color, failure, faint })   drop({ actor })
class VerifyMessages extends HTMLElement {
  flights = [];
  drops = [];
  connectedCallback() {
    this.canvas = document.createElement('canvas');
    this.append(this.canvas);
    this.ctx = this.canvas.getContext('2d');
  }
  add(flight) { this.flights.push(flight); if (this.flights.length > 400) this.flights.splice(0, this.flights.length - 400); }
  drop(drop) { this.drops.push({ ...drop, at: performance.now() }); }
  clear() { this.flights = []; this.drops = []; }
  get inFlight() { const now = performance.now(); return this.flights.filter((f) => f.depart <= now && now <= f.arrive).length; }

  render({ camera, scene, now, dpr, level, path }) {
    const { ctx, canvas } = this;
    const w = Math.round(camera.w * dpr); const h = Math.round(camera.h * dpr);
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, camera.w, camera.h);
    const at = (id) => { const p = scene.pos.get(id); return p && camera.toScreen(p.x, p.y); };
    const IMPACT = 380;

    this.flights = this.flights.filter((f) => now < f.arrive + IMPACT);
    ctx.globalCompositeOperation = 'lighter';
    const spots = new Set();
    for (const f of [...this.flights].reverse()) {
      if (now < f.depart) continue;
      const a = at(f.from); const b = at(f.to);
      if (!a || !b) continue;
      const t = Math.min(1, (now - f.depart) / Math.max(1, f.arrive - f.depart));
      const color = f.failure ? FAILURE : f.color;
      const fade = f.faint ? 0.22 : 1;
      if (f.from === f.to) { // a timer: an arc that closes around its actor
        const r = Math.max(10, scene.pos.get(f.from).r * camera.s + 7);
        ctx.strokeStyle = color; ctx.globalAlpha = 0.75 * (1 - Math.max(0, (now - f.arrive) / IMPACT));
        ctx.lineWidth = 2; ctx.lineCap = 'round';
        ctx.beginPath(); ctx.arc(a[0], a[1], r, -Math.PI / 2, -Math.PI / 2 + t * Math.PI * 2); ctx.stroke();
        ctx.globalAlpha = 1;
        continue;
      }
      const dx = b[0] - a[0]; const dy = b[1] - a[1];
      const cx = (a[0] + b[0]) / 2 - dy * 0.16; const cy = (a[1] + b[1]) / 2 + dx * 0.16;
      const point = (u) => [(1 - u) * (1 - u) * a[0] + 2 * (1 - u) * u * cx + u * u * b[0], (1 - u) * (1 - u) * a[1] + 2 * (1 - u) * u * cy + u * u * b[1]];
      if (t < 1) {
        const tail = 0.28;
        for (let i = 12; i >= 0; i--) {
          const u = Math.max(0, t - (tail * i) / 12);
          const [x, y] = point(u);
          ctx.fillStyle = color; ctx.globalAlpha = 0.6 * (1 - i / 13) * fade;
          ctx.beginPath(); ctx.arc(x, y, 3.6 * (1 - i / 15), 0, Math.PI * 2); ctx.fill();
        }
        const [x, y] = point(t);
        ctx.globalAlpha = fade;
        const g = ctx.createRadialGradient(x, y, 0, x, y, 14);
        g.addColorStop(0, '#ffffff'); g.addColorStop(0.25, color); g.addColorStop(1, 'transparent');
        ctx.fillStyle = g; ctx.beginPath(); ctx.arc(x, y, 14, 0, Math.PI * 2); ctx.fill();
        // the event it carries, by the chart's name, once the picture is close enough (or on a finding's path)
        // a name per spot: flights that cross one place in the same moment show only the newest's
        const spot = `${Math.round(x / 90)},${Math.round(y / 40)}`;
        // not over a body, whose own name is there
        const overBody = [...scene.pos.values()].some((p) => { const [px, py] = camera.toScreen(p.x, p.y); return Math.abs(px - x - 40) < 60 && Math.abs(py - y) < Math.max(18, p.r * camera.s + 14); });
        const named = f.name && !f.faint && (level !== 'systems' || path?.steps.has(f.step)) && !spots.has(spot) && !overBody;
        if (named) spots.add(spot);
        if (named) {
          ctx.globalCompositeOperation = 'source-over';
          ctx.font = '11px ui-monospace, "SF Mono", Menlo, monospace';
          ctx.textAlign = 'left'; ctx.textBaseline = 'middle';
          ctx.globalAlpha = 0.9 * Math.min(1, t * 4, (1 - t) * 4 + 0.2);
          ctx.fillStyle = 'rgba(6,8,20,0.75)';
          const w = ctx.measureText(f.name).width + 8;
          ctx.beginPath(); ctx.roundRect(x + 10, y - 17, w, 15, 4); ctx.fill();
          ctx.fillStyle = f.failure ? '#ff8a84' : '#e6e9ff';
          ctx.fillText(f.name, x + 14, y - 9.5);
          ctx.globalCompositeOperation = 'lighter';
        }
      } else { // arrived: a ring at the receiver
        const k = (now - f.arrive) / IMPACT;
        ctx.strokeStyle = color; ctx.globalAlpha = 0.8 * (1 - k) * fade; ctx.lineWidth = 2;
        ctx.beginPath(); ctx.arc(b[0], b[1], 6 + k * 22, 0, Math.PI * 2); ctx.stroke();
      }
    }
    ctx.globalAlpha = 1;
    ctx.globalCompositeOperation = 'source-over';

    // lost on a link: a red cross and fragments, for a second and a half
    const LOST = 1500;
    this.drops = this.drops.filter((d) => now - d.at < LOST);
    for (const d of this.drops) {
      const p = at(d.actor);
      if (!p) continue;
      const k = (now - d.at) / LOST;
      ctx.strokeStyle = FAILURE; ctx.fillStyle = FAILURE; ctx.lineWidth = 3; ctx.lineCap = 'round';
      ctx.globalAlpha = 1 - k;
      const s = 9 + k * 4;
      const [x, y] = [p[0], p[1] - 26 - k * 10];
      ctx.beginPath(); ctx.moveTo(x - s, y - s); ctx.lineTo(x + s, y + s); ctx.moveTo(x + s, y - s); ctx.lineTo(x - s, y + s); ctx.stroke();
      for (let i = 0; i < 8; i++) {
        const a = (i / 8) * Math.PI * 2 + 0.3;
        ctx.beginPath(); ctx.arc(p[0] + Math.cos(a) * (8 + k * 38), p[1] + Math.sin(a) * (8 + k * 38), 2.2 * (1 - k), 0, Math.PI * 2); ctx.fill();
      }
      ctx.globalAlpha = 1;
    }
  }
}
customElements.define('verify-messages', VerifyMessages);

// What a step's arrival looks like: whether it is a failure.
export const arrivesAsFailure = (step) => isFailure(step.event?.name) || step.event?.name === 'link.fail';
