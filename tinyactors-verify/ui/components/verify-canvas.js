import './verify-body.js';
import './verify-link.js';
import './verify-messages.js';
import './verify-sky.js';
import './verify-wires.js';
import { chartModel, nodes } from '../lib/charts.js';
import { CONDITION, isFailure, rgb } from '../lib/colors.js';
import { Camera } from '../lib/camera.js';
import { stateIcon } from '../lib/icons.js';
import { LEVEL, levelOf, Scene } from '../lib/scene.js';
import { arrivesAsFailure } from './verify-messages.js';

// <verify-canvas>: the infinite canvas. It owns the camera (drag to pan,
// wheel or pinch to zoom, click a body to go to it, Escape to go up), and
// in one frame loop places every layer, bottom to top: <verify-sky> (the
// shader), <verify-wires>, the bodies and link badges, <verify-messages>.
// Zoom decides the level: systems (stars), actors (planets in orbit),
// states (the focused actor's states as moons, a level deeper per zoom).
//
// Set `store` and `theater`. Events: `focus` { actor } when the actor the
// picture is about changes, `select` { actor }, `link` { link } on a click.
class VerifyCanvas extends HTMLElement {
  camera = new Camera();
  bodies = new Map(); // key -> element
  selected = undefined;
  focus = undefined;

  connectedCallback() {
    this.innerHTML = '<verify-sky></verify-sky><verify-wires></verify-wires><div class="bodies"></div><verify-messages></verify-messages><div class="tip" hidden></div>';
    this.sky = this.querySelector('verify-sky');
    this.wires = this.querySelector('verify-wires');
    this.layer = this.querySelector('.bodies');
    this.messages = this.querySelector('verify-messages');
    this.tip = this.querySelector('.tip');
    this.#input();
    new ResizeObserver(() => { this.camera.w = this.clientWidth; this.camera.h = this.clientHeight; }).observe(this);
  }

  attach(store, theater) {
    this.store = store; this.theater = theater;
    this.scene = new Scene(store);
    store.addEventListener('world', () => this.#reset());
    store.addEventListener('actor', (e) => { if (!this.scene.anchor(e.detail.group)) this.scene.relayout(); });
    theater.addEventListener('flight', (e) => this.#flight(e.detail));
    theater.addEventListener('step', (e) => this.#step(e.detail.step));
    // a link reports what it lost (AGENTS.md: the episode's observations); the loss bursts on the link
    theater.addEventListener('observation', (e) => {
      const o = e.detail.observation;
      if (o.kind === 'lost' && this.store.actors.get(o.actor)) this.messages.drop({ actor: o.actor });
    });
    theater.addEventListener('finding', (e) => this.#finding(e.detail.finding));
    theater.addEventListener('link', (e) => this.bodies.get(`link:${e.detail.change.id}`)?.changed());
    this.#reset();
    let last = performance.now();
    const frame = (now) => { this.#frame(now, now - last); last = now; requestAnimationFrame(frame); };
    requestAnimationFrame(frame);
  }

  #reset() {
    this.scene.relayout();
    this.messages?.clear();
    for (const el of this.bodies.values()) el.remove();
    this.bodies.clear();
    this.select(undefined);
    this.camera.w = this.clientWidth || innerWidth; this.camera.h = this.clientHeight || innerHeight;
    this.camera.fit(this.scene.layout.bounds);
  }

  // ── what the theater shows ──
  #flight({ step, cause, from, to, depart, arrive }) {
    const part = this.store.part(this.store.actors.get(from)?.group);
    // Verify's own bookkeeping (the episode passing observations on, the boundary monitors) is faint
    const quiet = (id) => { const a = this.store.actors.get(id); return a?.group === 'verify' && a.chart !== 'chooser'; };
    this.messages.add({ from, to, depart, arrive, color: this.store.look(part).fill, failure: arrivesAsFailure(step), faint: quiet(from) || quiet(to) });
  }
  #step(step) {
    const actor = this.store.actors.get(step.actor);
    if (!actor) return;
    if (step.configuration) actor.shown = step.configuration;
    actor.heat = 1;
    const failure = arrivesAsFailure(step) || (step.entered ?? []).some((s) => isFailure(s));
    this.bodies.get(`actor:${actor.id}`)?.pulse(failure);
    this.bodies.get(`part:${actor.group}`)?.pulse(failure);
    if (actor.id === this.focus) this.dispatchEvent(new CustomEvent('shown', { detail: { step } }));
  }
  #finding(finding) {
    const actor = this.store.actors.get(finding.actor);
    this.bodies.get(`actor:${finding.actor}`)?.alarm();
    if (actor) this.bodies.get(`part:${actor.group}`)?.alarm();
    for (const p of this.store.parts.values()) if (p.kind === 'monitor' && p.name === finding.promise) this.bodies.get(`part:${p.name}`)?.alarm();
  }

  // ── selection and the camera ──
  select(actorID) {
    this.selected = actorID;
    for (const [key, el] of this.bodies) el.toggleAttribute('selected', key === `actor:${actorID}`);
    this.dispatchEvent(new CustomEvent('select', { detail: { actor: actorID } }));
  }
  goToActor(actorID, scale = 3.4) {
    if (!this.scene.pos.has(actorID)) return;
    this.select(actorID);
    this.camera.flyTo(() => this.scene.pos.get(actorID) ?? this.camera, Math.max(scale, this.camera.s), 1000);
  }
  goToPart(name) {
    const p = this.scene.anchor(name);
    if (!p) return;
    this.select(undefined);
    this.camera.flyTo({ x: p.x, y: p.y }, Math.min(this.camera.w, this.camera.h) / (2 * (96 + 180)), 900);
  }
  up() {
    const level = levelOf(this.camera.s);
    if (level === 'states' && this.focus) {
      const p = this.scene.pos.get(this.focus);
      const group = p?.actor.group;
      if (group && this.scene.anchor(group)) return this.goToPart(group);
    }
    this.select(undefined);
    this.camera.fit(this.scene.layout.bounds, 900);
  }

  #input() {
    const pointers = new Map();
    let dragged = 0; let pinch;
    this.addEventListener('pointerdown', (e) => {
      if (e.target.closest('verify-chart, verify-palette, verify-timeline, button')) return;
      this.setPointerCapture(e.pointerId);
      pointers.set(e.pointerId, [e.clientX, e.clientY]);
      dragged = 0;
      if (pointers.size === 2) { const [a, b] = [...pointers.values()]; pinch = Math.hypot(a[0] - b[0], a[1] - b[1]); }
    });
    this.addEventListener('pointermove', (e) => {
      const prev = pointers.get(e.pointerId);
      if (!prev) return this.#hover(e);
      const dx = e.clientX - prev[0]; const dy = e.clientY - prev[1];
      pointers.set(e.pointerId, [e.clientX, e.clientY]);
      dragged += Math.abs(dx) + Math.abs(dy);
      if (pointers.size === 2) {
        const [a, b] = [...pointers.values()];
        const d = Math.hypot(a[0] - b[0], a[1] - b[1]);
        this.camera.zoomAt((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, d / (pinch || d));
        pinch = d;
      } else if (dragged > 4) { this.camera.pan(dx, dy); this.classList.add('dragging'); }
    });
    const end = (e) => {
      if (!pointers.delete(e.pointerId)) return;
      this.classList.remove('dragging');
      if (dragged <= 4 && pointers.size === 0) this.#click(e);
    };
    this.addEventListener('pointerup', end);
    this.addEventListener('pointercancel', (e) => pointers.delete(e.pointerId));
    this.addEventListener('wheel', (e) => {
      if (e.target.closest('verify-chart, verify-palette')) return;
      e.preventDefault();
      const r = this.getBoundingClientRect();
      this.camera.zoomAt(e.clientX - r.left, e.clientY - r.top, Math.exp(-e.deltaY * (e.ctrlKey ? 0.01 : 0.0016)));
    }, { passive: false });
    this.addEventListener('dblclick', (e) => {
      if (e.target.closest('verify-body, verify-link, verify-chart, verify-palette, verify-timeline')) return;
      const r = this.getBoundingClientRect();
      const [x, y] = this.camera.toWorld(e.clientX - r.left, e.clientY - r.top);
      this.camera.flyTo({ x, y }, this.camera.s * 2.4, 600);
    });
  }

  #click(e) {
    const el = e.target.closest?.('verify-body, verify-link');
    if (!el) return;
    const key = el.dataset.key;
    const [kind, ...rest] = key.split(':');
    const id = rest.join(':');
    if (kind === 'part') return this.goToPart(id);
    if (kind === 'actor') return this.goToActor(id);
    if (kind === 'link') return this.dispatchEvent(new CustomEvent('link', { detail: { link: id } }));
    if (kind === 'choice') return this.dispatchEvent(new CustomEvent('choice', { detail: { choice: id } }));
    if (kind === 'state') {
      const st = this.scene.states.find((s) => `state:${s.actor.id}:${s.node.id}` === key);
      if (st && st.node.children.length) this.camera.flyTo({ x: st.x, y: st.y }, Math.max(this.camera.s * 1.5, 60 / st.r), 800);
    }
  }

  #hover(e) {
    const el = e.target.closest?.('verify-body, verify-link');
    const text = el?.dataset.title;
    if (!text) { this.tip.hidden = true; return; }
    const r = this.getBoundingClientRect();
    this.tip.textContent = text;
    this.tip.hidden = false;
    this.tip.style.transform = `translate(${e.clientX - r.left + 14}px, ${e.clientY - r.top + 14}px)`;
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
    const level = levelOf(camera.s);
    this.dataset.level = level;
    const decay = Math.exp(-dt / 700);
    const glows = [];
    const populated = new Set();
    const onScreen = ([x, y], r) => x > -r - 40 && y > -r - 40 && x < camera.w + r + 40 && y < camera.h + r + 40;

    // the actor the picture is about: the selected one, or at the states level the one nearest the centre
    let focus = level === 'states' ? this.selected : undefined;
    if (level === 'states' && !focus) {
      let best = Math.min(camera.w, camera.h) * 0.4;
      for (const p of scene.pos.values()) {
        if (p.onLink) continue;
        const [x, y] = camera.toScreen(p.x, p.y);
        const d = Math.hypot(x - camera.w / 2, y - camera.h / 2);
        if (d < best) { best = d; focus = p.actor.id; }
      }
    }
    if (focus !== this.focus) { this.focus = focus; this.dispatchEvent(new CustomEvent('focus', { detail: { actor: focus } })); }

    // planets
    const heat = new Map();
    for (const p of scene.pos.values()) {
      const a = p.actor;
      a.heat = (a.heat ?? 0) * decay;
      if (a.ended !== undefined) a.endedShown ??= now;
      populated.add(a.group);
      heat.set(a.group, Math.max(heat.get(a.group) ?? 0, a.heat));
      if (p.onLink) continue;
      const part = store.part(a.group);
      const look = store.look(part);
      const xy = camera.toScreen(p.x, p.y);
      const r = Math.max(3, p.r * camera.s);
      if (!onScreen(xy, r)) continue;
      const el = this.#body(`actor:${a.id}`);
      el.setAttribute('kind', 'planet');
      const model = chartModel(store, a.chart);
      const atomic = model && nodes(model, a.shown ?? a.configuration).filter((n) => !n.children.length).pop();
      el.setAttribute('icon', atomic ? stateIcon(atomic) : look.icon);
      el.color = look.fill;
      el.toggleAttribute('ended', a.ended !== undefined);
      el.toggleAttribute('focus', a.id === focus);
      el.dataset.title = `${a.chart} · ${(a.shown ?? a.configuration ?? []).filter((id) => !model || !model.byId.get(id)?.children.length).join(', ')}`;
      el.place(...xy, r);
      if (a.heat > 0.04) glows.push({ x: xy[0], y: xy[1], r: Math.max(6, r * 1.6), heat: a.heat, color: rgb(look.fill) });
    }
    this.populated = populated;

    // stars
    for (const p of scene.layout.parts.values()) {
      const look = store.look(p.part);
      const xy = camera.toScreen(p.x, p.y);
      const r = Math.max(level === 'systems' ? 18 : 12, p.r * camera.s);
      const h = (heat.get(p.part.name) ?? 0) * 0.7;
      glows.unshift({ x: xy[0], y: xy[1], r: r * 1.8, heat: h, color: rgb(look.fill) });
      if (!onScreen(xy, r)) continue;
      const el = this.#body(`part:${p.part.name}`);
      el.setAttribute('kind', 'star');
      el.setAttribute('part', p.part.kind);
      el.setAttribute('icon', look.icon);
      el.color = look.fill;
      el.dataset.title = look.title ?? p.part.name;
      el.place(...xy, r);
    }

    // link badges
    for (const link of store.links.values()) {
      const at = scene.layout.links.get(link.id);
      if (!at) continue;
      const xy = camera.toScreen(at.x, at.y);
      if (!onScreen(xy, 30)) continue;
      const el = this.#body(`link:${link.id}`, 'verify-link');
      if (el.getAttribute('condition') !== link.condition) el.setAttribute('condition', link.condition ?? 'up');
      el.dataset.title = `${link.from} → ${link.to} · ${link.type} · ${link.condition}`;
      el.place(...xy, Math.min(1.5, Math.max(0.7, camera.s * 1.3)));
      const c = CONDITION[link.condition];
      if (link.condition !== 'up' && c) glows.push({ x: xy[0], y: xy[1], r: 26, heat: 0.4 + 0.25 * Math.sin(now / 300), color: rgb(c.color) });
    }

    // the focused actor's states: moons, and their children inside them as far as the zoom shows
    if (focus) {
      const fp = scene.pos.get(focus);
      const fill = store.look(store.part(fp?.actor.group)).fill;
      for (const st of scene.statesOf(focus, camera.s)) {
        const xy = camera.toScreen(st.x, st.y);
        const r = st.r * camera.s;
        if (r < 4 || !onScreen(xy, r)) continue;
        const el = this.#body(`state:${focus}:${st.node.id}`);
        el.setAttribute('kind', 'moon');
        el.setAttribute('icon', stateIcon(st.node));
        el.toggleAttribute('active', st.active);
        el.toggleAttribute('compound', st.node.children.length > 0);
        el.toggleAttribute('open', st.node.children.length > 0 && r >= 36);
        el.style.zIndex = String(10 + st.depth);
        el.color = st.node.kind === 'final' ? '#94a3b8' : fill;
        el.dataset.title = st.node.id;
        el.place(...xy, r);
        if (st.active && !st.node.children.length) glows.push({ x: xy[0], y: xy[1], r: r * 1.4, heat: 0.5, color: rgb(fill) });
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
      el.dataset.title = `${q.question}?`;
      el.place(x + r * 0.9 + 6, y - r * 0.9 - 6, 11);
      glows.push({ x, y, r: r * 2, heat: 0.5 + 0.3 * Math.sin(now / 250), color: rgb('#ffd479') });
    }

    for (const [key, el] of this.bodies) if (!el.seen) { el.remove(); this.bodies.delete(key); }
    const view = { camera, scene, store, now, dpr: devicePixelRatio || 1, level, selected: this.selected, focus, populated, glows };
    this.sky.render(view);
    this.wires.render(view);
    this.messages.render(view);
  }
}
customElements.define('verify-canvas', VerifyCanvas);
export { LEVEL };
