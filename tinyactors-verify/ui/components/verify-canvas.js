import './verify-body.js';
import './verify-link.js';
import './verify-messages.js';
import './verify-sky.js';
import './verify-wires.js';
import './verify-data.js';
import { Labels } from '../lib/labels.js';
import { chartModel, nodes } from '../lib/charts.js';
import { CONDITION, isFailure, rgb } from '../lib/colors.js';
import { Camera } from '../lib/camera.js';
import { Scene } from '../lib/scene.js';
import { PLANET, STAR } from '../lib/layout.js';
import { arrivesAsFailure } from './verify-messages.js';

const clamp01 = (v) => Math.max(0, Math.min(1, v));
const ramp = (v, from, to) => clamp01((v - from) / (to - from));
const LONG_PRESS = 480;

// <verify-canvas>: the infinite canvas. It owns the camera and, in one frame
// loop, places every layer, bottom to top: <verify-sky> (the shader),
// <verify-wires> (links, transitions, causes), the bodies, link badges and
// states, <verify-messages>. Zoom is continuous and the picture stays one
// kind: parts are stars, actors planets in orbit, an actor's states its
// moons, a compound state's children moons of that moon, down to the
// atomic states; a parallel state's regions are separate orbits. A body
// appears as you approach it, and only the level in focus and the one
// above it carry legible names. Transitions are paths between moons.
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
  acted = false; // once someone acted, the beckoning stops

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
    // the next frame is asked for first: a frame that throws is logged and skipped, it never stops the picture
    const frame = (now) => {
      requestAnimationFrame(frame);
      try { this.#frame(now, now - last); } catch (error) { if (!this.failed) console.error('verify: a frame failed:', error); this.failed = error; }
      last = now;
    };
    requestAnimationFrame(frame);
  }

  // A new world, or the same one rewound: a rewind keeps the camera and the selection, so a replay plays where you look.
  #reset() {
    const keep = this.camera.fitScale && this.level !== 'systems' ? { x: this.camera.x, y: this.camera.y, s: this.camera.s, selected: this.selected } : undefined;
    this.invalidateProjection();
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
    if (step.configuration) actor.shown = step.configuration.length ? step.configuration : (step.entered ?? []).slice(-1);
    for (const id of step.entered ?? []) this.bodies.get(`state:${actor.id}:${id}`)?.pulse(isFailure(id));
    actor.heat = 1;
    const now = performance.now();
    for (const t of step.transitions ?? []) this.fired.set(`${actor.id}|${t.source}|${t.event}`, now);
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

  // The story of the path told up to its index-th explained step: what is told so far lights, the step being told rings.
  tellTo(index) {
    const path = this.path;
    if (!path?.finding.explanation) return;
    const told = path.finding.explanation.slice(0, index + 1);
    const steps = new Set(); const actors = new Set();
    // a told step brings in the steps of the path up to it, so the curves join the told actors
    const last = told.at(-1)?.step;
    for (const id of path.finding.path ?? []) { steps.add(id); const s = this.store.steps.get(id); if (s) actors.add(s.actor); if (id === last) break; }
    for (const e of told) { steps.add(e.step); actors.add(e.actor); if (e.from) actors.add(e.from); }
    path.told = { steps, actors };
    path.now = told.at(-1)?.actor;
    this.bodies.get(`actor:${path.now}`)?.pulse();
  }

  // The story told up to one step of the path: the steps before it light, its actor rings, and the camera goes there.
  tellStep(stepID, actor) {
    const path = this.path;
    if (!path) return;
    const steps = new Set(); const actors = new Set();
    for (const id of path.finding.path ?? []) { steps.add(id); const s = this.store.steps.get(id); if (s) actors.add(s.actor); if (id === stepID) break; }
    if (actor) actors.add(actor);
    path.told = { steps, actors };
    path.now = actor;
    this.bodies.get(`actor:${actor}`)?.pulse();
    if (!actor || !this.scene.pos.has(actor)) return;
    // into the space the story panel leaves: right of it on a wide screen, above it on a phone
    const panel = document.querySelector('verify-story:not([hidden])')?.getBoundingClientRect();
    const s = Math.max(this.camera.s, this.camera.fitScale * 1.6);
    const wide = panel && panel.width < this.camera.w * 0.6;
    const dx = panel ? (wide ? -(panel.right / 2) : 0) / s : 0;
    const dy = panel && !wide ? (this.camera.h - panel.top) / 2 / s : 0;
    this.camera.flyTo(() => { const p = this.scene.pos.get(actor) ?? this.camera; return { x: p.x + dx, y: p.y + dy }; }, s, 700);
  }

  // ── selection and the camera ──
  select(actorID) {
    this.selected = actorID;
    for (const [key, el] of this.bodies) el.toggleAttribute('selected', key === `actor:${actorID}`);
    this.dispatchEvent(new CustomEvent('select', { detail: { actor: actorID } }));
  }
  // Goes to an actor; `open` zooms until its moons fill the screen.
  goToActor(actorID, { open = true } = {}) {
    if (!this.scene.pos.has(actorID)) return;
    this.select(actorID);
    const s = open ? this.scene.focusScale(this.camera) : Math.max(this.camera.s, this.camera.fitScale * 2.2);
    this.camera.flyTo(() => this.scene.pos.get(actorID) ?? this.camera, s, 1000);
  }
  // the actor into the space a panel on the right leaves (the chart overlay), at the scale the camera has
  // (on a phone, a sheet over the bottom: the actor into the space above it)
  aside(actorID, panel) {
    if (!this.scene.pos.has(actorID) || !panel) return;
    const s = this.camera.s;
    const wide = panel.width <= this.camera.w * 0.6;
    const dx = wide ? (this.camera.w - panel.left) / 2 / s : 0;
    const dy = wide ? 0 : (this.camera.h - panel.top) / 2 / s;
    this.camera.flyTo(() => { const p = this.scene.pos.get(actorID) ?? this.camera; return { x: p.x + dx, y: p.y + dy }; }, s, 600);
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
    const hit = (e) => document.elementFromPoint(e.clientX, e.clientY)?.closest?.('verify-body, verify-link, verify-data');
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
      const box = this.getBoundingClientRect(); this.hover = { x: e.clientX - box.left, y: e.clientY - box.top };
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
    this.addEventListener('pointerleave', () => { this.hover = undefined; });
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
    const el = document.elementFromPoint(e.clientX, e.clientY)?.closest?.('verify-body, verify-link, verify-data');
    if (!el) return;
    const [kind, ...rest] = el.dataset.key.split(':');
    const id = rest.join(':');
    const at = { x: e.clientX, y: e.clientY };
    const tell = (type, detail) => this.dispatchEvent(new CustomEvent(type, { detail: { ...detail, ...at } }));
    // a person (a driver, or the actor of one): what they can do now, right there
    const driverOf = (name) => this.store.parts.get(name)?.kind === 'driver';
    if (kind === 'part' && driverOf(id)) { const a = [...this.store.actors.values()].find((x) => x.group === id); if (a) return tell('driver', { actor: a.id }); }
    if (kind === 'actor' && driverOf(this.store.actors.get(id)?.group)) return tell('driver', { actor: id });
    if (kind === 'data') return tell('data', { actor: id });
    if (kind === 'part') return this.goToPart(id);
    if (kind === 'actor') {
      this.goToActor(id);
      if (this.store.mode === 'live') tell('data', { actor:id });
      return;
    }
    if (kind === 'link') return tell('link', { link: id });
    if (kind === 'choice') return this.dispatchEvent(new CustomEvent('choice', { detail: { choice: id } }));
    if (kind === 'state') {
      // a moon: the camera follows it in until its own moons fill the screen (an atomic one, until it reads)
      const [actor, ...state] = id.split(':');
      const stateID = state.join(':');
      const at = () => this.scene.statesOf(actor)?.bodies.find((b) => b.node.id === stateID);
      const b = at();
      if (!b) return;
      this.select(actor);
      const extent = b.node.children.length ? b.r * 3.6 : b.r * 6;
      this.camera.flyTo(() => at() ?? this.camera, (0.4 * Math.min(this.camera.w, this.camera.h - 130)) / extent, 900);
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

  // Overview and Waterfall reserve screen locations for the same planets
  // that orbit their services in Engine. The HUD provides the text and
  // touch targets, while the sky, pulses and flights stay on this canvas.
  project(hud) {
    this.rearrange = hud && !matchMedia('(prefers-reduced-motion: reduce)').matches;
    this.hud = hud;
    this.projected = null;
    this.wires.hidden = !!hud;
    this.tip.hidden = true;
    if (!hud) this.scene.frame(performance.now());
  }

  invalidateProjection() { this.projected = null; }

  #projectFrame(now, dt) {
    const { w, h } = this.camera;
    const camera = { w, h, x:w/2, y:h/2, s:1, toScreen:(x,y) => [x,y] };
    if (!this.projected) {
      const pos = new Map();
      const bounds = this.hud.getBoundingClientRect();
      const trace = this.hud.querySelector('.trace')?.getBoundingClientRect();
      const viewport = this.hud.querySelector('.cosmos')?.getBoundingClientRect() ?? bounds;
      for (const slot of this.hud.querySelectorAll('[data-body]')) {
        const id = slot.dataset.body;
        const rect = slot.getBoundingClientRect();
        if (rect.top < viewport.top || rect.bottom > viewport.bottom || rect.left < (trace?.left ?? 0) || rect.right > (trace?.right ?? w)) continue;
        const actor = this.store.actors.get(id);
        if (actor) pos.set(id, { x:rect.left + rect.width/2, y:rect.top + rect.height/2, r:rect.width/2, actor });
      }
      const moons = new Set();
      for (const slot of this.hud.querySelectorAll('[data-moon]')) {
        const {owner,moon,nested,active} = slot.dataset;
        const rect = slot.getBoundingClientRect();
        if (rect.top < viewport.top || rect.bottom > viewport.bottom) continue;
        const key = 'state:'+owner+':'+moon;
        moons.add(key);
        const body = this.#body(key);
        body.setAttribute('kind','moon');
        body.setAttribute('icon',nested === 'true' ? 'orbit' : '');
        body.toggleAttribute('compound',nested === 'true');
        body.toggleAttribute('active',active === 'true');
        body.color = active === 'true' ? '#6ff2cf' : '#acc2ff';
        body.depth = 1;
        body.place(rect.left+rect.width/2,rect.top+rect.height/2,rect.width/2);
        body.setName(0,0,false);
        if (this.rearrange) body.animate([{scale:0.2,opacity:0},{scale:1,opacity:1}],{duration:400,easing:'ease-out'});
      }
      for (const [key,el] of this.bodies) {
        if (moons.has(key)) continue;
        if (!key.startsWith('actor:') || !pos.has(key.slice(6))) { el.remove(); this.bodies.delete(key); }
      }
      for (const [id,p] of pos) {
        const body = this.#body('actor:' + id);
        body.setAttribute('kind','planet');
        body.setAttribute('icon',this.store.look(this.store.part(p.actor.group)).icon);
        body.removeAttribute('runtime');
        body.removeAttribute('focus');
        body.color = this.store.look(this.store.part(p.actor.group)).fill;
        body.depth = 1;
        const old = body.at;
        body.place(p.x,p.y,p.r);
        if (this.rearrange && old && Math.hypot(old.x-p.x,old.y-p.y)>4) {
          body.animate([{transform:'translate('+old.x+'px,'+old.y+'px)'},{transform:body.style.transform}],
            {duration:440,easing:'cubic-bezier(.22,.66,.23,1)'});
        }
        body.setName(0,0,false);
      }
      this.rearrange = false;
      this.projected = { pos };
    }
    const glows = [];
    for (const p of this.projected.pos.values()) {
      p.actor.heat *= Math.exp(-dt / 700);
      const color = this.store.look(this.store.part(p.actor.group)).fill;
      glows.push({ x:p.x, y:p.y, r:p.r*2, heat:0.3+p.actor.heat*0.65, color:rgb(color) });
    }
    const view = { camera, scene:this.projected, now, dpr:devicePixelRatio || 1, glows, level:'actors' };
    this.sky.render(view);
    this.messages.render(view);
  }

  #frame(now, dt) {
    const { camera, scene, store } = this;
    if (!camera.w) return;
    this.theater.tick(now);
    if (this.hud) return this.#projectFrame(now,dt);
    camera.tick(now);
    scene.frame(now);
    for (const el of this.bodies.values()) el.seen = false;
    const level = this.level;
    // how far apart neighbouring stars stand on screen: names and data read only when there is room for them
    const room = Math.min(240, ...(() => { const xs = [...scene.layout.parts.values()].filter((p) => p.part.kind !== 'verify'); const out = []; for (const a of xs) { let best = Infinity; for (const b of xs) if (a !== b && Math.abs(a.y - b.y) < 60) best = Math.min(best, Math.abs(a.x - b.x)); if (best < Infinity) out.push(best); } return out.length ? [out.sort((x, y) => x - y)[Math.floor(out.length / 2)]] : [240]; })()) * camera.s;
    const roomy = ramp(room, 70, 110); // a name needs about 90 px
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
    const labelAt = (r) => ramp(r, 6, 11) * (1 - ramp(r, 260, 520)); // the level in focus and the one above read
    const moons = []; // per actor whose moons show: { actor, bodies, rings }
    // planets
    const heat = new Map();
    for (const p of scene.pos.values()) {
      const a = p.actor;
      a.heat = (a.heat ?? 0) * decay;
      populated.add(a.group);
      heat.set(a.group, Math.max(heat.get(a.group) ?? 0, a.heat));
      if (p.onLink) continue;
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
      el.toggleAttribute('onpath', !!path?.actors.has(a.id) && (!path.told || path.told.actors.has(a.id)));
      el.toggleAttribute('telling', path?.now === a.id);
      const name = a.name ?? a.chart;
      el.dataset.title = `${name} · ${leaves.map((n) => n.id).join(', ')}`;
      el.place(...xy, r);
      let alpha = ramp(r, 5, 9) * (1 - ramp(r, 260, 520));
      if (p.runtime && a.heat < 0.15) alpha *= 0.35;
      el.label(name, alpha);
      if (a.heat > 0.04 && (!p.runtime || a.heat > 0.15)) glows.push({ x: xy[0], y: xy[1], r: Math.max(6, r * 1.6), heat: a.heat * (p.runtime ? 0.5 : 1), color: rgb(look.fill) });
    }
    this.populated = populated;

    // moons: an actor's states, then theirs, down to the atomic ones, wherever its planet is big enough
    for (const p of scene.pos.values()) {
      if (p.onLink || p.r * camera.s < 13) continue;
      const states = scene.statesOf(p.actor.id);
      if (!states) continue;
      const a = p.actor;
      const active = new Set(a.shown ?? a.configuration ?? []);
      const fill = store.look(store.part(a.group)).fill;
      const shown = new Map();
      for (const b of states.bodies) {
        if (b.region) continue;
        const r = b.r * camera.s;
        if (r < 1.6) continue;
        const xy = camera.toScreen(b.x, b.y);
        if (!onScreen(xy, r)) continue;
        const el = this.#body(`state:${a.id}:${b.node.id}`);
        el.setAttribute('kind', 'moon');
        el.toggleAttribute('compound', b.node.children.length > 0);
        el.toggleAttribute('active', active.has(b.node.id));
        el.toggleAttribute('ended', a.ended !== undefined);
        el.toggleAttribute('onpath', false);
        el.setAttribute('icon', b.node.kind === 'final' ? 'flag' : b.node.kind === 'history' ? 'history' : '');
        el.color = fill;
        el.dataset.title = `${b.node.id} · ${b.node.kind === 'state' ? (b.node.children.length ? 'compound' : 'atomic') : b.node.kind}`;
        el.style.zIndex = String(5 + b.depth);
        el.place(...xy, r);
        el.depth = ramp(r, 1.6, 5);
        el.label(b.node.id, labelAt(r));
        shown.set(b.node.id, { b, x: xy[0], y: xy[1], r });
        if (active.has(b.node.id) && !b.node.children.length) glows.push({ x: xy[0], y: xy[1], r: Math.max(6, r * 1.8), heat: 0.3, color: rgb(fill) });
      }
      moons.push({ actor: a, planet: p, states, shown, labelAt });
    }

    // what each actor holds, beside the body it belongs to: beside its planet once the planet shows (every variable
    // once it is large), else, for a part of one actor (a service of the world, a person), beside the part's star
    const members = new Map();
    for (const p of scene.pos.values()) if (!p.onLink && !p.runtime) members.set(p.actor.group, [...(members.get(p.actor.group) ?? []), p]);
    for (const [group, list] of members) {
      const part = store.parts.get(group);
      for (const p of list) {
        const a = p.actor;
        if (!a.variables) continue;
        const r = p.r * camera.s;
        const star = scene.layout.of.get(group);
        let at; let rows = 1; let alpha = 1;
        if (r >= 9) {
          const [x, y] = camera.toScreen(p.x, p.y); rows = r >= 60 ? 0 : 1; alpha = ramp(r, 9, 16);
          // full, it stands left of the whole moon system, clear of every orbit
          const reach = rows ? 0 : Math.max(p.r, ...(scene.statesOf(a.id)?.bodies ?? []).map((b) => Math.hypot(b.x - p.x, b.y - p.y) + b.r)) * camera.s;
          at = rows ? [x, y + r + 34] : [x - reach - 18, y - 20];
        }
        else if (list.length === 1 && star && (part?.kind === 'processor' || part?.kind === 'driver') && !(level === 'systems' && star.r < STAR.processor - 4)) { const [x, y] = camera.toScreen(star.x, star.y); const sr = Math.max(level === 'systems' ? 18 : 12, star.r * camera.s); at = [x, y + sr * 0.75 + 38]; }
        if (!at || !onScreen(at, 120) || (level === 'systems' && room < 60)) continue;
        const el = this.#body(`data:${a.id}`, 'verify-data');
        el.show(a, { rows, meta: part?.meta ?? {} });
        el.toggleAttribute('left', !rows);
        el.dataset.title = `${a.name ?? a.chart}: its data`;
        el.place(at[0], at[1], alpha);
      }
    }

    // stars
    for (const p of scene.layout.parts.values()) {
      const look = store.look(p.part);
      const runtime = p.part.kind === 'verify';
      const xy = camera.toScreen(p.x, p.y);
      // a device's own service (smaller in the layout) and a promise stay small: what a person draws first is bigger
      const minor = p.part.kind === 'monitor' || p.r < STAR.processor - 4;
      const r = runtime ? Math.max(7, p.r * camera.s * 0.6) : Math.max(level === 'systems' ? (minor ? 10 : 18) : minor ? 8 : 12, p.r * camera.s);
      const h = Math.max(0, ...(p.part.members ?? [p.part.name]).map((m) => heat.get(m) ?? 0)) * 0.7;
      if (!runtime || h > 0.1) glows.unshift({ x: xy[0], y: xy[1], r: r * 1.8, heat: h, color: rgb(look.fill) });
      if (!onScreen(xy, r)) continue;
      const el = this.#body(`part:${p.part.name}`);
      el.setAttribute('kind', 'star');
      el.setAttribute('part', p.part.kind);
      el.toggleAttribute('actionable', p.part.kind === 'driver' && !this.acted);
      el.toggleAttribute('runtime', runtime);
      el.toggleAttribute('awake', runtime && h > 0.1);
      // the rest recede until they act: a promise lights up when it judges, a part when one of its actors steps
      el.toggleAttribute('minor', minor);
      el.toggleAttribute('quiet', !runtime && (p.part.kind === 'monitor' || h < 0.08)); // a promise judges all the time: it lights only when broken
      el.setAttribute('icon', look.icon);
      el.color = look.fill;
      el.dataset.title = look.title ?? p.part.name;
      el.place(...xy, r);
      el.depth = 1 - 0.85 * ramp(PLANET * camera.s, 30, 70); // among moons, the stars step back
      el.label(p.part.name, (level === 'states' ? 0.15 : 1) * (runtime ? 0.45 : 1) * (minor && level === 'systems' ? 0.8 : 1));
    }

    // link badges
    for (const link of store.links.values()) {
      const at = scene.layout.links.get(link.id);
      if (!at) continue;
      if (level === 'systems' && (link.condition ?? 'up') === 'up' && (scene.layout.of.get(link.to)?.r ?? 99) < STAR.processor - 4) continue;
      const xy = camera.toScreen(at.x, at.y);
      if (!onScreen(xy, 30)) continue;
      const el = this.#body(`link:${link.id}`, 'verify-link');
      if (el.getAttribute('condition') !== link.condition) el.setAttribute('condition', link.condition ?? 'up');
      el.toggleAttribute('actionable', !this.acted);
      el.dataset.title = `${link.id} · ${link.condition}`;
      el.toggleAttribute('onpath', !!path?.links.has(link.id) && (!path.told || path.told.actors.has(link.actor)));
      el.place(...xy, Math.min(1.5, Math.max(0.8, camera.s * 1.3)));
      el.label(link.id, level === 'actors' ? 1 : 0); // among the systems, the icon and its condition only
      const c = CONDITION[link.condition];
      if (link.condition !== 'up' && c) glows.push({ x: xy[0], y: xy[1], r: 26, heat: 0.4 + 0.25 * Math.sin(now / 300), color: rgb(c.color) });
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
    // names: laid out together, so none covers another or a body; the focus and the path first, then what acted
    // how far a body's ring reaches (the halo's scale in verify.css while it is marked)
    const halo = (el) => el.hasAttribute('telling') ? 1.9 : el.hasAttribute('onpath') ? 1.6 : el.hasAttribute('focus') || el.hasAttribute('selected') ? 1.5 : 1;
    const labels = new Labels();
    // the panels over the canvas hide what is under them, so a name never goes there
    { const c = this.getBoundingClientRect(); for (const p of document.querySelectorAll('verify-story:not([hidden]), verify-inspector:not([hidden]), verify-chart:not([hidden]), verify-timeline')) { const r = p.getBoundingClientRect(); if (r.width) labels.box(r.left - c.left, r.top - c.top, r.right - c.left, r.bottom - c.top); } }
    for (const el of this.bodies.values()) {
      if (el.localName === 'verify-data' && el.style.opacity !== '0') { const r = el.getBoundingClientRect(); const c = this.getBoundingClientRect(); if (r.width) labels.box(r.left - c.left, r.top - c.top, r.right - c.left, r.bottom - c.top); continue; }
      if (el.nameAlpha === undefined || !el.setName) continue;
      const at = el.at; if (!at) continue;
      // a star's halo reaches past its disc
      if (el.getAttribute('kind') !== 'question') labels.body(at.x, at.y, el.localName === 'verify-link' ? at.r : el.getAttribute('kind') === 'star' ? at.r * 1.45 : at.r * halo(el));
      if (el.nameAlpha < 0.02) { el.setName(0, 0, false); continue; }
      const kind = el.getAttribute('kind');
      const priority = (el.hasAttribute('focus') || el.hasAttribute('selected') || el.hasAttribute('telling') ? 100 : 0)
        + (el.hasAttribute('onpath') ? 50 : 0) + (el.hasAttribute('active') ? 20 : 0) + (el.hasAttribute('alarm') ? 40 : 0)
        + (kind === 'question' ? 90 : kind === 'star' ? 30 : kind === 'planet' ? 25 : el.localName === 'verify-link' ? 10 : 15)
        + 30 * (this.store.actors.get(el.dataset.key?.slice(6))?.heat ?? 0) + el.nameAlpha * 5 + Math.min(10, at.r / 4);
      const { w, h } = el.nameBox;
      labels.name({ x: at.x, y: at.y, r: el.localName === 'verify-link' ? 16 * (el.scale || 1) : kind === 'star' ? at.r * Math.max(1.45, halo(el)) : at.r * halo(el), w, h, priority, set: (dx, dy, shown) => el.setName(dx, dy, shown) });
    }
    labels.place();
    const view = { camera, scene, store, now, dpr: devicePixelRatio || 1, level, selected: this.selected, focus, moons, fired: this.fired, populated, glows, path, hover: this.hover };
    this.sky.render(view);
    this.wires.render(view);
    this.messages.render(view);
  }
}
customElements.define('verify-canvas', VerifyCanvas);
