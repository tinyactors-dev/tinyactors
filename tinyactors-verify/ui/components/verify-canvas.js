import './verify-body.js';
import './verify-link.js';
import './verify-messages.js';
import './verify-sky.js';
import './verify-state.js';
import './verify-wires.js';
import { chartModel, nodes } from '../lib/charts.js';
import { CONDITION, isFailure, rgb } from '../lib/colors.js';
import { Camera } from '../lib/camera.js';
import { CHART, Scene } from '../lib/scene.js';
import { arrivesAsFailure } from './verify-messages.js';

const clamp01 = (v) => Math.max(0, Math.min(1, v));
const ramp = (v, from, to) => clamp01((v - from) / (to - from));
const LONG_PRESS = 480;

// <verify-canvas>: the infinite canvas. It owns the camera and, in one frame
// loop, places every layer, bottom to top: <verify-sky> (the shader),
// <verify-wires> (links, transitions, causes), the bodies, link badges and
// states, <verify-messages>. Zoom decides the level: systems (stars),
// actors (planets in orbit), states (the actor in focus opens into its
// chart, every state a <verify-state> and every transition a path; names
// grow readable as you zoom in, and the levels around fade).
//
// Input is pointer events, so mouse, pen and touch share one path: drag or
// one finger pans, the wheel or two fingers zoom, a click or tap selects
// and goes there, a long press or a two-finger tap shows what a hover
// shows, Escape goes up.
//
// Set `store` and `theater` with attach(). Events: `focus` { actor },
// `select` { actor }, `link` { link }.
class VerifyCanvas extends HTMLElement {
  camera = new Camera();
  bodies = new Map(); // key -> element
  fired = new Map(); // `${actor}|${source}|${events}` -> when it fired (performance.now())
  selected = undefined;
  focus = undefined;
  path = undefined; // a finding's path: { finding, steps, actors, links }

  connectedCallback() {
    this.innerHTML = '<verify-sky></verify-sky><verify-wires></verify-wires><div class="bodies"></div><verify-messages></verify-messages><div class="tip" hidden></div>';
    this.sky = this.querySelector('verify-sky');
    this.wires = this.querySelector('verify-wires');
    this.layer = this.querySelector('.bodies');
    this.messages = this.querySelector('verify-messages');
    this.tip = this.querySelector('.tip');
    this.#input();
    new ResizeObserver(() => {
      const fitted = this.camera.fitScale && Math.abs(this.camera.s - this.camera.fitScale) < 1e-6;
      this.camera.w = this.clientWidth; this.camera.h = this.clientHeight;
      if (this.scene && (fitted || !this.camera.fitScale)) this.camera.fit(this.scene.layout.bounds);
    }).observe(this);
  }

  attach(store, theater) {
    this.store = store; this.theater = theater;
    this.scene = new Scene(store);
    store.addEventListener('world', () => this.#reset());
    store.addEventListener('actor', (e) => { if (!this.scene.anchor(e.detail.group)) this.scene.relayout(); });
    theater.addEventListener('flight', (e) => this.#flight(e.detail));
    theater.addEventListener('step', (e) => this.#step(e.detail.step));
    theater.addEventListener('finding', (e) => this.#finding(e.detail.finding));
    theater.addEventListener('link', (e) => this.bodies.get(`link:${e.detail.change.id}`)?.changed());
    // a link reports what it lost (its `lost` observation); the loss bursts on the link
    theater.addEventListener('observation', (e) => {
      const o = e.detail.observation;
      if (o.kind === 'lost' && this.store.actors.get(o.actor)) this.messages.drop({ actor: o.actor });
    });
    this.#reset();
    let last = performance.now();
    const frame = (now) => { this.#frame(now, now - last); last = now; requestAnimationFrame(frame); };
    requestAnimationFrame(frame);
  }

  // A new world, or the same one rewound: a rewind keeps the camera and the selection, so a replay plays where you look.
  #reset() {
    const keep = this.camera.fitScale && this.level !== 'systems' ? { x: this.camera.x, y: this.camera.y, s: this.camera.s, selected: this.selected } : undefined;
    this.scene.relayout();
    this.messages?.clear();
    for (const el of this.bodies.values()) el.remove();
    this.bodies.clear();
    this.fired.clear();
    this.path = undefined;
    this.select(undefined);
    this.camera.w = this.clientWidth || innerWidth; this.camera.h = this.clientHeight || innerHeight;
    this.camera.fit(this.scene.layout.bounds);
    if (keep) {
      Object.assign(this.camera, { x: keep.x, y: keep.y, s: keep.s });
      // the selected actor comes back with the world; the camera keeps following it round its orbit
      if (this.store.actors.has(keep.selected)) {
        this.select(keep.selected);
        this.camera.follow = () => this.scene.pos.get(keep.selected) ?? this.camera;
      }
    }
  }

  get level() { return this.scene.levelOf(this.camera); }

  // ── what the theater shows ──
  #flight({ step, from, to, depart, arrive }) {
    const part = this.store.part(this.store.actors.get(from)?.group);
    // Verify's own bookkeeping (the episode passing observations on, the boundary monitors) is faint
    const quiet = (id) => { const a = this.store.actors.get(id); return a?.group === 'verify' && a.chart !== 'chooser'; };
    this.messages.add({ from, to, depart, arrive, name: step.event?.name, step: step.id, color: this.store.look(part).fill, failure: arrivesAsFailure(step), faint: quiet(from) || quiet(to) });
  }
  #step(step) {
    const actor = this.store.actors.get(step.actor);
    if (!actor) return;
    if (step.configuration) actor.shown = step.configuration.length ? step.configuration : (step.entered ?? []);
    actor.heat = 1;
    const now = performance.now();
    for (const t of step.transitions ?? []) this.fired.set(`${actor.id}|${t.source}|${t.event}`, now);
    for (const id of step.entered ?? []) this.bodies.get(`state:${actor.id}:${id}`)?.entered();
    const failure = arrivesAsFailure(step) || (step.entered ?? []).some((s) => isFailure(s));
    this.bodies.get(`actor:${actor.id}`)?.pulse(failure);
    this.bodies.get(`part:${actor.group}`)?.pulse(failure);
  }
  #finding(finding) {
    const actor = this.store.actors.get(finding.actor);
    this.bodies.get(`actor:${finding.actor}`)?.alarm();
    if (actor) this.bodies.get(`part:${actor.group}`)?.alarm();
    for (const p of this.store.parts.values()) if (p.kind === 'monitor' && p.name === finding.promise) this.bodies.get(`part:${p.name}`)?.alarm();
  }

  // ── a finding's cause: its path lit across bodies, links and the timeline ──
  showPath(finding) {
    if (!finding) { this.path = undefined; this.classList.remove('tracing'); this.dispatchEvent(new CustomEvent('path', { detail: undefined })); return; }
    const steps = new Set(finding.path ?? []);
    if (finding.cause) steps.add(finding.cause);
    const actors = new Set([finding.actor]);
    for (const id of steps) { const s = this.store.steps.get(id); if (s) actors.add(s.actor); }
    const links = new Set([...this.store.links.values()].filter((l) => actors.has(l.actor)).map((l) => l.id));
    this.path = { finding, steps, actors, links };
    this.classList.add('tracing');
    this.dispatchEvent(new CustomEvent('path', { detail: this.path }));
    // the camera takes in every actor on the path
    const at = [...actors].map((id) => this.scene.pos.get(id)).filter((p) => p && !p.runtime);
    if (at.length) {
      const b = { x0: Math.min(...at.map((p) => p.x)) - 140, x1: Math.max(...at.map((p) => p.x)) + 140, y0: Math.min(...at.map((p) => p.y)) - 140, y1: Math.max(...at.map((p) => p.y)) + 140 };
      const pad = Math.min(56, this.camera.w * 0.08); // room for the names at the edges
      const s = Math.min((this.camera.w - 2 * pad) / (b.x1 - b.x0), (this.camera.h - 150 - 2 * pad) / (b.y1 - b.y0));
      this.camera.flyTo({ x: (b.x0 + b.x1) / 2, y: (b.y0 + b.y1) / 2 + 30 / s }, s, 900);
    }
  }

  // ── selection and the camera ──
  select(actorID) {
    this.selected = actorID;
    for (const [key, el] of this.bodies) el.toggleAttribute('selected', key === `actor:${actorID}`);
    this.dispatchEvent(new CustomEvent('select', { detail: { actor: actorID } }));
  }
  // Goes to an actor; `open` zooms until its chart fills the screen.
  goToActor(actorID, { open = true } = {}) {
    if (!this.scene.pos.has(actorID)) return;
    this.select(actorID);
    const s = open ? this.scene.chartScale(this.camera, actorID) : Math.max(this.camera.s, this.camera.fitScale * 2.2);
    this.camera.flyTo(() => this.scene.pos.get(actorID) ?? this.camera, s, 1000);
  }
  goToPart(name) {
    const p = this.scene.anchor(name);
    if (!p) return;
    this.select(undefined);
    this.camera.flyTo({ x: p.x, y: p.y }, Math.min(this.camera.w, this.camera.h - 120) / (2 * (96 + 120)), 900);
  }
  up() {
    if (this.path) return this.showPath(undefined);
    if (this.level === 'states' && this.focus) {
      const group = this.scene.pos.get(this.focus)?.actor.group;
      if (group && this.scene.anchor(group)) return this.goToPart(group);
    }
    this.select(undefined);
    this.camera.fit(this.scene.layout.bounds, 900);
  }

  #input() {
    const pointers = new Map();
    let dragged = 0; let pinch; let press; let twoDown = 0;
    const hit = (e) => document.elementFromPoint(e.clientX, e.clientY)?.closest?.('verify-body, verify-link, verify-state');
    this.addEventListener('pointerdown', (e) => {
      if (e.target.closest('verify-palette, verify-timeline, button')) return;
      this.setPointerCapture(e.pointerId);
      pointers.set(e.pointerId, [e.clientX, e.clientY]);
      this.tip.hidden = true;
      dragged = 0;
      clearTimeout(press);
      if (pointers.size === 1) press = setTimeout(() => { if (dragged <= 6 && pointers.size === 1) { this.#tip(hit(e), e); dragged = Infinity; } }, LONG_PRESS);
      if (pointers.size === 2) { const [a, b] = [...pointers.values()]; pinch = Math.hypot(a[0] - b[0], a[1] - b[1]); twoDown = performance.now(); }
    });
    this.addEventListener('pointermove', (e) => {
      const prev = pointers.get(e.pointerId);
      if (!prev) { if (e.pointerType === 'mouse') this.#tip(hit(e), e); return; }
      const dx = e.clientX - prev[0]; const dy = e.clientY - prev[1];
      pointers.set(e.pointerId, [e.clientX, e.clientY]);
      dragged += Math.abs(dx) + Math.abs(dy);
      if (pointers.size === 2) {
        const [a, b] = [...pointers.values()];
        const d = Math.hypot(a[0] - b[0], a[1] - b[1]);
        const r = this.getBoundingClientRect();
        this.camera.zoomAt((a[0] + b[0]) / 2 - r.left, (a[1] + b[1]) / 2 - r.top, d / (pinch || d));
        pinch = d;
      } else if (dragged > 6 && dragged !== Infinity) { this.camera.pan(dx, dy); this.classList.add('dragging'); }
    });
    const end = (e) => {
      const at = pointers.get(e.pointerId);
      if (!at) return;
      const wasTwo = pointers.size === 2;
      pointers.delete(e.pointerId);
      clearTimeout(press);
      this.classList.remove('dragging');
      // a two-finger tap: what a hover shows, at the point between the fingers
      if (wasTwo && dragged <= 12 && performance.now() - twoDown < 350) { this.#tip(hit(e), e); dragged = Infinity; return; }
      if (dragged <= 6 && pointers.size === 0) this.#click(e);
    };
    this.addEventListener('pointerup', end);
    this.addEventListener('pointercancel', (e) => { pointers.delete(e.pointerId); clearTimeout(press); });
    this.addEventListener('wheel', (e) => {
      if (e.target.closest('verify-palette, verify-timeline')) return;
      e.preventDefault();
      const r = this.getBoundingClientRect();
      this.camera.zoomAt(e.clientX - r.left, e.clientY - r.top, Math.exp(-e.deltaY * (e.ctrlKey ? 0.01 : 0.0016)));
    }, { passive: false });
    this.addEventListener('dblclick', (e) => {
      if (hit(e) || e.target.closest('verify-palette, verify-timeline')) return;
      const r = this.getBoundingClientRect();
      const [x, y] = this.camera.toWorld(e.clientX - r.left, e.clientY - r.top);
      this.camera.flyTo({ x, y }, this.camera.s * 2.4, 600);
    });
  }

  #click(e) {
    const el = document.elementFromPoint(e.clientX, e.clientY)?.closest?.('verify-body, verify-link, verify-state');
    if (!el) return;
    const [kind, ...rest] = el.dataset.key.split(':');
    const id = rest.join(':');
    if (kind === 'part') return this.goToPart(id);
    if (kind === 'actor') return this.goToActor(id);
    if (kind === 'link') return this.dispatchEvent(new CustomEvent('link', { detail: { link: id } }));
    if (kind === 'choice') return this.dispatchEvent(new CustomEvent('choice', { detail: { choice: id } }));
    if (kind === 'state') {
      // a container: zoom until it fills the screen
      const b = this.chart?.boxes.find((x) => `state:${this.chart.actor.id}:${x.node.id}` === el.dataset.key);
      if (b && b.node.children.length && b.kind !== 'root') {
        this.camera.flyTo({ x: b.x + b.w / 2, y: b.y + b.h / 2 }, Math.min(this.camera.w * 0.85 / b.w, (this.camera.h - 150) * 0.85 / b.h), 800);
      }
    }
  }

  #tip(el, e) {
    const text = el?.dataset.title;
    if (!text) { this.tip.hidden = true; return; }
    const r = this.getBoundingClientRect();
    this.tip.textContent = text;
    this.tip.hidden = false;
    // a finger covers what is under it: on touch the tip sits centred well above the touch
    const touch = e.pointerType === 'touch';
    const x = touch ? e.clientX - r.left - this.tip.offsetWidth / 2 : Math.min(e.clientX - r.left + 14, r.width - this.tip.offsetWidth - 8);
    const y = e.clientY - r.top - (touch ? 84 : 44);
    this.tip.style.transform = `translate(${Math.max(8, Math.min(x, r.width - this.tip.offsetWidth - 8))}px, ${Math.max(8, y)}px)`;
  }

  // ── one frame ──
  #body(key, tag = 'verify-body') {
    let el = this.bodies.get(key);
    if (!el) {
      el = document.createElement(tag);
      el.dataset.key = key;
      this.layer.append(el);
      this.bodies.set(key, el);
    }
    el.seen = true;
    return el;
  }

  #frame(now, dt) {
    const { camera, scene, store } = this;
    if (!camera.w) return;
    this.theater.tick(now);
    camera.tick(now);
    scene.frame(now);
    for (const el of this.bodies.values()) el.seen = false;
    const level = this.level;
    this.dataset.level = level;
    const decay = Math.exp(-dt / 700);
    const glows = [];
    const populated = new Set();
    const path = this.path;
    const onScreen = ([x, y], r) => x > -r - 60 && y > -r - 60 && x < camera.w + r + 60 && y < camera.h + r + 60;

    // the actor the picture is about: the selected one, or at the states level the one nearest the centre
    let focus = level === 'states' ? this.selected : undefined;
    if (level === 'states' && !scene.pos.has(focus)) {
      focus = undefined;
      let best = Math.min(camera.w, camera.h) * 0.6;
      for (const p of scene.pos.values()) {
        if (p.onLink || p.runtime) continue;
        const [x, y] = camera.toScreen(p.x, p.y);
        const d = Math.hypot(x - camera.w / 2, y - camera.h / 2);
        if (d < best) { best = d; focus = p.actor.id; }
      }
    }
    if (focus !== this.focus) { this.focus = focus; this.dispatchEvent(new CustomEvent('focus', { detail: { actor: focus } })); }
    const chart = focus ? scene.chartOf(focus) : undefined;
    this.chart = chart;
    // how far the actor in focus has opened into its chart
    const open = chart ? ramp(camera.s * CHART, 0.42 * Math.min(camera.w, camera.h), 0.6 * Math.min(camera.w, camera.h)) : 0;

    // planets
    const heat = new Map();
    for (const p of scene.pos.values()) {
      const a = p.actor;
      a.heat = (a.heat ?? 0) * decay;
      populated.add(a.group);
      heat.set(a.group, Math.max(heat.get(a.group) ?? 0, a.heat));
      if (p.onLink) continue;
      if (a.id === focus && open > 0.5) continue; // it opened into its chart
      const look = store.look(store.part(a.group));
      const xy = camera.toScreen(p.x, p.y);
      const r = Math.max(p.runtime ? 2.5 : 3.5, p.r * camera.s);
      if (!onScreen(xy, r)) continue;
      const el = this.#body(`actor:${a.id}`);
      el.setAttribute('kind', 'planet');
      el.toggleAttribute('runtime', !!p.runtime);
      el.toggleAttribute('awake', !!p.runtime && a.heat > 0.15);
      const model = chartModel(store, a.chart);
      const leaves = model ? nodes(model, a.shown ?? a.configuration).filter((n) => !n.children.length) : [];
      const final = leaves.some((n) => n.kind === 'final');
      el.setAttribute('icon', final ? 'flag' : '');
      el.color = look.fill;
      el.toggleAttribute('ended', a.ended !== undefined);
      el.toggleAttribute('focus', a.id === focus);
      el.toggleAttribute('onpath', !!path?.actors.has(a.id));
      const name = a.name ?? a.chart;
      el.dataset.title = `${name} · ${leaves.map((n) => n.id).join(', ')}`;
      el.place(...xy, r);
      el.depth = 1 - 0.8 * open; // the open chart is the level in focus; the sky steps back
      let alpha = ramp(r, 5, 9);
      if (level === 'states') alpha *= 0.3;
      if (p.runtime && a.heat < 0.15) alpha *= 0.35;
      el.label(name, alpha);
      if (a.heat > 0.04 && (!p.runtime || a.heat > 0.15)) glows.push({ x: xy[0], y: xy[1], r: Math.max(6, r * 1.6), heat: a.heat * (p.runtime ? 0.5 : 1), color: rgb(look.fill) });
    }
    this.populated = populated;

    // stars
    for (const p of scene.layout.parts.values()) {
      const look = store.look(p.part);
      const runtime = p.part.kind === 'verify';
      const xy = camera.toScreen(p.x, p.y);
      const r = runtime ? Math.max(7, p.r * camera.s * 0.6) : Math.max(level === 'systems' ? 18 : 12, p.r * camera.s);
      const h = (heat.get(p.part.name) ?? 0) * 0.7;
      if ((!runtime || h > 0.1) && open < 0.5) glows.unshift({ x: xy[0], y: xy[1], r: r * 1.8, heat: h * (1 - open), color: rgb(look.fill) });
      if (!onScreen(xy, r)) continue;
      const el = this.#body(`part:${p.part.name}`);
      el.setAttribute('kind', 'star');
      el.setAttribute('part', p.part.kind);
      el.toggleAttribute('runtime', runtime);
      el.toggleAttribute('awake', runtime && h > 0.1);
      el.setAttribute('icon', look.icon);
      el.color = look.fill;
      el.dataset.title = look.title ?? p.part.name;
      el.place(...xy, r);
      el.depth = 1 - 0.95 * open;
      el.label(p.part.name, (level === 'states' ? 0.15 : 1) * (runtime ? 0.45 : 1));
    }

    // link badges
    for (const link of store.links.values()) {
      const at = scene.layout.links.get(link.id);
      if (!at) continue;
      const xy = camera.toScreen(at.x, at.y);
      if (!onScreen(xy, 30)) continue;
      const el = this.#body(`link:${link.id}`, 'verify-link');
      if (el.getAttribute('condition') !== link.condition) el.setAttribute('condition', link.condition ?? 'up');
      el.dataset.title = `${link.id} · ${link.condition}`;
      el.toggleAttribute('onpath', !!path?.links.has(link.id));
      el.place(...xy, Math.min(1.5, Math.max(0.8, camera.s * 1.3)));
      el.label(link.id, level === 'states' ? 0.2 : level === 'actors' ? 1 : 0.6);
      const c = CONDITION[link.condition];
      if (link.condition !== 'up' && c) glows.push({ x: xy[0], y: xy[1], r: 26, heat: 0.4 + 0.25 * Math.sin(now / 300), color: rgb(c.color) });
    }

    // the actor in focus, opened: its chart's states where layoutChart put them
    if (chart && open > 0) {
      const fill = store.look(store.part(chart.actor.group)).fill;
      const active = new Set(chart.actor.shown ?? chart.actor.configuration ?? []);
      const font = chart.font * camera.s;
      for (const b of chart.boxes) {
        const [x, y] = camera.toScreen(b.x, b.y);
        const w = b.w * camera.s; const h = b.h * camera.s;
        if (x > camera.w + 40 || y > camera.h + 40 || x + w < -40 || y + h < -40) continue;
        const key = `state:${chart.actor.id}:${b.node.id}`;
        const el = this.#body(key, 'verify-state');
        const name = b.kind === 'root' ? (chart.actor.name ?? chart.actor.chart) : b.node.generatedId ? '' : b.node.id;
        if (el.getAttribute('name') !== name) el.setAttribute('name', name);
        if (el.getAttribute('kind') !== b.kind) el.setAttribute('kind', b.kind);
        el.toggleAttribute('active', active.has(b.node.id) || b.kind === 'root');
        el.toggleAttribute('ended', chart.actor.ended !== undefined);
        el.dataset.title = b.kind === 'root' ? name : `${b.node.id} · ${b.node.kind}`;
        el.style.zIndex = String(10 + b.depth);
        el.style.opacity = open.toFixed(2);
        el.color = fill;
        // the level in focus reads, the levels around fade: a container's name dims once its children read
        const readable = ramp(font, 6, 9.5);
        const container = b.node.children.length > 0 && b.kind !== 'collapsed';
        el.place(x, y, w, h, Math.min(font, container ? 15 : 17), readable * (container && b.kind !== 'root' ? 0.75 : 1));
        if (active.has(b.node.id) && !container) glows.push({ x: x + w / 2, y: y + h / 2, r: Math.max(w, h) * 0.5, heat: 0.35, color: rgb(fill) });
      }
    }

    // a question for a person: a marker over the actor that asks it, until someone answers
    for (const q of store.choices.values()) {
      const p = scene.pos.get(q.actor);
      if (!p) continue;
      const [x, y] = camera.toScreen(p.x, p.y);
      const r = Math.max(3, p.r * camera.s);
      const el = this.#body(`choice:${q.id}`);
      el.setAttribute('kind', 'question');
      el.setAttribute('icon', 'circle-help');
      el.color = '#ffd479';
      el.dataset.title = q.question;
      el.place(x + r * 0.9 + 10, y - r * 0.9 - 10, 16);
      el.label(q.question, 1);
      glows.push({ x, y, r: r * 2, heat: 0.5 + 0.3 * Math.sin(now / 250), color: rgb('#ffd479') });
    }

    for (const [key, el] of this.bodies) if (!el.seen) { el.remove(); this.bodies.delete(key); }
    const view = { camera, scene, store, now, dpr: devicePixelRatio || 1, level, selected: this.selected, focus, chart, open, fired: this.fired, populated, glows, path };
    this.sky.render(view);
    this.wires.render(view);
    this.messages.render(view);
  }
}
customElements.define('verify-canvas', VerifyCanvas);
