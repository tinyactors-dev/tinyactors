import './verify-icon.js';
import { CONDITION, FAILURE, isFailure } from '../lib/colors.js';

// <verify-timeline>: time, along the bottom. The time commands the server
// offers (pause, step, run, fast, next timer, rewind) as icon buttons, and
// the last half minute as lanes, one per part: a dot for each step as the
// picture shows it, a red diamond for a finding, a coloured bar where a
// link's condition changed, a faint tick every 5 s of simulated time. No
// readout: hovering shows the simulated seconds at the pointer. A click on a
// dot goes to its actor. While a finding's path is shown, its steps ring in
// gold and the rest fade.
//   attach(store, theater)   showPath(path)
//   Events: `actor` { actor }, `palette`, `findings` { finding }, `choice`.
const WINDOW = 30000;

class VerifyTimeline extends HTMLElement {
  marks = [];
  connectedCallback() {
    if (this.firstChild) return;
    this.innerHTML = `<div class="time"></div><canvas></canvas>
      <button type="button" class="choice" title="A question for you" hidden><verify-icon name="circle-help"></verify-icon></button>
      <button type="button" class="findings" title="Findings" hidden><verify-icon name="shield-alert"></verify-icon><b></b></button>
      <button type="button" class="palette" title="Commands (⌘K)"><verify-icon name="command"></verify-icon></button>`;
    this.canvas = this.querySelector('canvas');
    this.ctx = this.canvas.getContext('2d');
    this.querySelector('.palette').addEventListener('click', () => this.dispatchEvent(new CustomEvent('palette', { bubbles: true })));
    this.querySelector('.choice').addEventListener('click', () => this.dispatchEvent(new CustomEvent('choice', { bubbles: true })));
    this.canvas.addEventListener('pointermove', (e) => {
      const r = this.canvas.getBoundingClientRect();
      const at = this.#simAt(e.clientX - r.left);
      this.canvas.title = at === undefined ? '' : `${(at / 1000).toFixed(1)} s`;
    });
    this.querySelector('.findings').addEventListener('click', () => this.dispatchEvent(new CustomEvent('findings', { bubbles: true })));
    this.canvas.addEventListener('click', (e) => {
      const r = this.canvas.getBoundingClientRect();
      const x = e.clientX - r.left; const y = e.clientY - r.top;
      let best; let d = 12;
      for (const m of this.marks) { const dd = Math.hypot(m.x - x, m.y - y); if (dd < d && m.actor) { d = dd; best = m; } }
      if (best) this.dispatchEvent(new CustomEvent('actor', { bubbles: true, detail: { actor: best.actor } }));
    });
  }

  attach(store, theater) {
    this.store = store;
    this.events = [];
    theater.addEventListener('step', (e) => this.#push({ kind: 'step', step: e.detail.step }));
    theater.addEventListener('finding', (e) => { this.#push({ kind: 'finding', finding: e.detail.finding }); this.#findings(); });
    theater.addEventListener('link', (e) => this.#push({ kind: 'link', change: e.detail.change }));
    store.addEventListener('world', () => { this.events = []; this.#findings(); this.refresh(); });
    store.addEventListener('clock', () => this.#clock());
    store.addEventListener('command', () => this.refresh());
    const questions = () => { this.querySelector('.choice').hidden = !store.choices.size; };
    store.addEventListener('choice', questions); store.addEventListener('chosen', questions); store.addEventListener('world', questions);
    this.#findings(); questions(); // the world arrived before the timeline attached
    this.refresh();
    const frame = () => { this.#draw(); requestAnimationFrame(frame); };
    requestAnimationFrame(frame);
  }

  showPath(path) {
    this.path = path;
    this.querySelector('.findings').toggleAttribute('on', !!path);
  }

  #push(e) { e.t = this.frozen ?? performance.now(); e.at = e.step?.at ?? e.finding?.at ?? e.change?.at ?? this.store.clock.now; this.events.push(e); while (this.events.length && e.t - this.events[0].t > WINDOW) this.events.shift(); }
  #findings() {
    const b = this.querySelector('.findings');
    // the run's findings, or else the world's kept ones: the best first tour, so it shows from the start
    const n = this.store.findings.length || this.store.kept.length;
    b.hidden = !n;
    b.toggleAttribute('kept', !this.store.findings.length);
    b.title = this.store.findings.length ? 'What went wrong, and why' : 'A kept finding: what went wrong, and why';
    b.querySelector('b').textContent = n || '';
    b.classList.remove('new'); void b.offsetWidth; b.classList.add('new');
  }
  #clock() {
    const { running, speed } = this.store.clock;
    this.toggleAttribute('running', !!running);
    for (const b of this.querySelectorAll('.time button')) {
      const n = b.dataset.name; const want = Number(b.dataset.speed || (n === 'clock.fast' ? 4 : 1));
      b.toggleAttribute('on', ((n === 'clock.run' || n === 'clock.fast') && running && (want > 1) === (speed > 1)) || (n === 'clock.pause' && !running));
    }
  }

  async refresh() {
    const commands = (await this.store.commands()).filter((c) => c.group === 'time');
    const time = this.querySelector('.time');
    const key = commands.map((c) => c.name + JSON.stringify(c.args)).join();
    if (key !== this.key) {
      this.key = key;
      time.innerHTML = '';
      for (const c of commands) {
        const b = document.createElement('button');
        b.type = 'button'; b.title = c.title ?? c.name; b.dataset.name = c.name; b.dataset.speed = c.args?.speed ?? '';
        b.innerHTML = `<verify-icon name="${c.icon}"></verify-icon>`;
        b.addEventListener('click', () => this.dispatchEvent(new CustomEvent('time', { bubbles: true, detail: { command: c } })));
        time.append(b);
      }
    }
    this.#clock();
  }

  // The simulated time at a point of the lanes: interpolated between the events around it.
  #simAt(x) {
    if (!this.X || !this.events.length) return undefined;
    if (x >= this.w - 10) return this.store.clock.now;
    let best;
    for (const e of this.events) if (Math.abs(this.X(e.t) - x) < Math.abs((best ? this.X(best.t) : Infinity) - x)) best = e;
    return best?.at;
  }

  #draw() {
    const { canvas, ctx, store } = this;
    if (!store) return;
    const dpr = devicePixelRatio || 1;
    const w = canvas.clientWidth; const h = canvas.clientHeight;
    if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) { canvas.width = Math.round(w * dpr); canvas.height = Math.round(h * dpr); }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);
    const parts = [...store.parts.values()].filter((p) => p.kind !== 'link');
    const lane = new Map(parts.map((p, i) => [p.name, i]));
    const laneH = (h - 6) / Math.max(1, parts.length);
    // paused, the lanes stand still, so what led up to the pause stays to look at
    if (!store.clock.running) this.frozen ??= performance.now();
    else if (this.frozen) { const gap = performance.now() - this.frozen; for (const e of this.events) e.t += gap; this.frozen = undefined; }
    const now = this.frozen ?? performance.now();
    const X = (t) => w - 8 - ((now - t) / WINDOW) * (w - 16);
    this.X = X; this.w = w;
    // ticks: where simulated time passed a multiple of 5 s; the right edge is now
    ctx.fillStyle = 'rgba(200,210,255,0.16)';
    for (let i = 1; i < this.events.length; i++) {
      const a = this.events[i - 1]; const b = this.events[i];
      if (Math.floor(a.at / 5000) !== Math.floor(b.at / 5000)) ctx.fillRect(Math.round(X(b.t)), 0, 1, h);
    }
    ctx.fillStyle = this.store.clock.running ? 'rgba(255,212,121,0.7)' : 'rgba(200,210,255,0.35)';
    ctx.fillRect(w - 8, 2, 2, h - 4);
    ctx.fillStyle = 'rgba(160,180,255,0.05)';
    parts.forEach((p, i) => { if (i % 2) ctx.fillRect(0, 3 + i * laneH, w, laneH); });
    this.marks = [];
    for (const e of this.events) {
      const x = X(e.t);
      if (x < 0 || e.t > now) continue;
      if (e.kind === 'link') {
        ctx.fillStyle = CONDITION[e.change.condition]?.color ?? '#fff';
        ctx.globalAlpha = 0.8; ctx.fillRect(x - 1, 0, 2, h); ctx.globalAlpha = 1;
        continue;
      }
      if (e.kind === 'finding') {
        const a = store.actors.get(e.finding.actor);
        const y = 3 + ((lane.get(a?.group) ?? 0) + 0.5) * laneH;
        ctx.fillStyle = FAILURE;
        ctx.beginPath(); ctx.moveTo(x, y - 6); ctx.lineTo(x + 6, y); ctx.lineTo(x, y + 6); ctx.lineTo(x - 6, y); ctx.fill();
        this.marks.push({ x, y, actor: e.finding.actor });
        continue;
      }
      const a = store.actors.get(e.step.actor);
      if (!a || !lane.has(a.group)) continue;
      const y = 3 + (lane.get(a.group) + 0.5) * laneH;
      const failure = isFailure(e.step.event?.name) || (e.step.entered ?? []).some((s) => isFailure(s));
      const onPath = this.path?.steps.has(e.step.id);
      ctx.fillStyle = failure ? FAILURE : store.look(store.part(a.group)).fill;
      ctx.globalAlpha = this.path && !onPath ? 0.15 : Math.max(0.25, 1 - (now - e.t) / WINDOW);
      ctx.beginPath(); ctx.arc(x, y, failure ? 3.2 : 2.4, 0, Math.PI * 2); ctx.fill();
      ctx.globalAlpha = 1;
      if (onPath) { ctx.strokeStyle = '#ffd479'; ctx.lineWidth = 1.5; ctx.beginPath(); ctx.arc(x, y, 5.5, 0, Math.PI * 2); ctx.stroke(); }
      this.marks.push({ x, y, actor: a.id });
    }
  }
}
customElements.define('verify-timeline', VerifyTimeline);
