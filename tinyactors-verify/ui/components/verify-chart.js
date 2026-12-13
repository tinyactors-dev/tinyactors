import '@tinyactors/scxmljs/view';
import './verify-icon.js';
import { chartModel, nodes } from '../lib/charts.js';

// <verify-chart>: one actor's whole chart, drawn by scxmljs's <scxml-view>,
// over the canvas (the C key). It runs nothing of its own: the view shows a
// session that mirrors the simulation, so its active states are the actor's
// and a transition the actor takes (as the picture shows it, or as a story
// tells it) lights up there.
//   show(actorID)   tell(step)   close()   toggle(actorID)
class VerifyChart extends HTMLElement {
  connectedCallback() {
    this.hidden = true;
    this.innerHTML = '<header><verify-icon name="workflow"></verify-icon><span class="who"></span><code class="chart"></code><button type="button" class="x" title="Close (C)" aria-label="Close"><verify-icon name="x"></verify-icon></button></header><scxml-view interactive="false" announce="off" warnings="off" direction="auto"></scxml-view>';
    this.view = this.querySelector('scxml-view');
    this.querySelector('.x').addEventListener('click', () => this.close());
    addEventListener('keydown', (e) => { if (e.key === 'Escape' && !this.hidden) { this.close(); e.stopPropagation(); } }, true);
  }
  get isOpen() { return !this.hidden; }
  // the store and the theater it follows: a step shown on the canvas is shown here too
  bind(store, theater) {
    this.store = store;
    theater.addEventListener('step', (e) => { if (!this.telling && e.detail.step?.actor === this.actor) this.mirror?.take(e.detail.step); });
    store.addEventListener('world', () => this.close());
  }
  toggle(actorID) { if (this.isOpen && (!actorID || actorID === this.actor)) this.close(); else if (actorID) this.show(actorID); }
  show(actorID) {
    const actor = this.store.actors.get(actorID);
    if (!actor) return;
    const model = chartModel(this.store, actor.chart, () => this.isOpen && this.actor === actorID && this.show(actorID));
    this.actor = actorID;
    this.telling = false;
    this.querySelector('.who').textContent = actor.name ?? actorID;
    this.querySelector('.chart').textContent = actor.chart;
    this.hidden = false;
    if (!model) return;
    this.mirror = new Mirror(model, actor.configuration);
    this.view.session = this.mirror;
  }
  // a story's step: the actor's states as that step left them, and its transition lit
  tell(step) {
    if (!this.isOpen || !step || step.actor !== this.actor || !this.mirror) return;
    this.telling = true;
    this.mirror.take(step);
  }
  close() {
    this.hidden = true;
    this.actor = undefined;
    this.mirror = undefined;
    if (this.view) this.view.session = undefined;
  }
}

// What <scxml-view> reads of a session, from the simulation's steps: the
// model, the active states, a clock, and microstep and macrostep events.
class Mirror extends EventTarget {
  status = 'running';
  clock = { now: () => performance.now() };
  signal = new AbortController().signal;
  constructor(model, configuration = []) {
    super();
    this.model = model;
    this.active = new Set(nodes(model, configuration));
  }
  get configuration() { return [...this.active]; }
  isActiveNode(node) { return this.active.has(node); }
  send() {}
  // one step of the actor: the transitions it took (found in the model by source, event and targets), what it left and entered
  take(step) {
    const { model } = this;
    const transitions = (step.transitions ?? []).map((t) => (model.byId.get(t.source)?.transitions ?? []).find((x) =>
      (t.event ? x.events?.includes(t.event) : !x.events?.length) && (x.targets ?? []).map((n) => n.id).join(' ') === (t.targets ?? []).join(' '))).filter(Boolean);
    const exited = nodes(model, step.exited);
    const entered = nodes(model, step.entered);
    for (const n of exited) this.active.delete(n);
    for (const n of entered) this.active.add(n);
    if (step.configuration?.length) this.active = new Set(nodes(model, step.configuration));
    this.dispatchEvent(Object.assign(new Event('microstep'), { transitions, exited, entered }));
    this.dispatchEvent(Object.assign(new Event('macrostep'), { event: step.event ? { name: step.event.name ?? step.event } : undefined }));
  }
}

customElements.define('verify-chart', VerifyChart);
