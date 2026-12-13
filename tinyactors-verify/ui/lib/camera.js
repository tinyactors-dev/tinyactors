// The infinite canvas's camera: a point in the world at the centre of the
// screen, and a scale. It zooms around a point, pans, and flies.
export const MIN_SCALE = 0.06;
export const MAX_SCALE = 2000;
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const ease = (t) => (t < 0.5 ? 4 * t * t * t : 1 - (-2 * t + 2) ** 3 / 2);

export class Camera {
  x = 0; y = 0; s = 1; w = 1; h = 1;
  #fly;
  follow; // () => {x, y}: keeps a moving body at the centre

  toScreen(x, y) { return [(x - this.x) * this.s + this.w / 2, (y - this.y) * this.s + this.h / 2]; }
  toWorld(sx, sy) { return [(sx - this.w / 2) / this.s + this.x, (sy - this.h / 2) / this.s + this.y]; }

  zoomAt(sx, sy, factor) {
    const [wx, wy] = this.toWorld(sx, sy);
    this.s = clamp(this.s * factor, MIN_SCALE, MAX_SCALE);
    if (!this.follow) { this.x = wx - (sx - this.w / 2) / this.s; this.y = wy - (sy - this.h / 2) / this.s; }
    this.#fly = undefined;
  }
  pan(dx, dy) { this.x -= dx / this.s; this.y -= dy / this.s; this.#fly = undefined; this.follow = undefined; }

  // Flies to a point (or a moving one, a function) at a scale, zooming out on the way when it is far.
  flyTo(to, s, ms = 900) {
    const target = typeof to === 'function' ? to : () => to;
    const from = { x: this.x, y: this.y, s: this.s };
    const end = target();
    const far = Math.hypot(end.x - from.x, end.y - from.y) * Math.min(from.s, s) / Math.max(this.w, 1);
    this.#fly = { from, target, s: clamp(s, MIN_SCALE, MAX_SCALE), t0: performance.now(), ms, dip: far > 0.8 ? Math.min(0.6, far * 0.25) : 0 };
    this.follow = typeof to === 'function' ? to : undefined;
  }
  fit(b, ms = 0) {
    const pad = Math.min(56, this.w * 0.08); // room for the outer bodies' names
    const s = Math.min((this.w - 2 * pad) / (b.x1 - b.x0), (this.h - 90 - 2 * pad) / (b.y1 - b.y0));
    this.fitScale = s;
    const to = { x: (b.x0 + b.x1) / 2, y: (b.y0 + b.y1) / 2 + 30 / s };
    this.follow = undefined;
    if (ms) this.flyTo(to, s, ms); else Object.assign(this, to, { s: clamp(s, MIN_SCALE, MAX_SCALE) });
  }
  get flying() { return !!this.#fly; }

  tick(now) {
    const f = this.#fly;
    if (f) {
      const t = Math.min(1, (now - f.t0) / f.ms);
      const e = ease(t);
      const to = f.target();
      const ls = Math.log(f.from.s) + (Math.log(f.s) - Math.log(f.from.s)) * e - f.dip * Math.sin(Math.PI * t);
      this.s = Math.exp(ls);
      this.x = f.from.x + (to.x - f.from.x) * e;
      this.y = f.from.y + (to.y - f.from.y) * e;
      if (t >= 1) this.#fly = undefined;
    } else if (this.follow) {
      const to = this.follow();
      this.x += (to.x - this.x) * 0.2; this.y += (to.y - this.y) * 0.2;
    }
  }
}
