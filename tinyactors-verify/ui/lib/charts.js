// Compiled charts (scxmljs's model), by name, and a session that mirrors an
// actor from the stream so <scxml-view> can draw it without running it.
import { compile, documentOrder, MacrostepEvent, MicrostepEvent, parseSCXML, realClock } from '@tinyactors/scxmljs/trusted';

const models = new Map();

// The chart's model, or undefined until it has compiled (then `onReady`).
export function chartModel(store, name, onReady) {
  if (!models.has(name)) {
    const source = store.charts[name]?.source;
    if (!source) return undefined;
    const entry = { model: undefined, waiting: [] };
    models.set(name, entry);
    Promise.resolve()
      .then(() => compile(parseSCXML(source), { source }))
      .then((model) => { entry.model = model; for (const f of entry.waiting) f(model); entry.waiting = []; })
      .catch((error) => console.warn(`verify: chart ${name} does not compile`, error));
  }
  const entry = models.get(name);
  if (!entry.model && onReady) entry.waiting.push(onReady);
  return entry.model;
}
export function forgetCharts() { models.clear(); }

// The ids of a model's states that are active, as nodes.
export const nodes = (model, ids = []) => ids.map((id) => model.byId.get(id)).filter(Boolean);

// What <scxml-view> reads from a session, filled from the stream's steps.
// It sends nothing itself: the view's `scxml-send` is turned into a command.
export class MirrorSession extends EventTarget {
  #active = new Set();
  #abort = new AbortController();
  clock = realClock;
  status = 'running';
  constructor(model, configuration) {
    super();
    this.model = model;
    this.sessionId = 'mirror';
    for (const n of nodes(model, configuration)) this.#active.add(n);
  }
  get signal() { return this.#abort.signal; }
  get configuration() { return [...this.#active].sort(documentOrder); }
  activeStateIds() { return this.configuration.map((s) => s.id); }
  isActive(id) { return this.#active.has(this.model.byId.get(id)); }
  isActiveNode(s) { return this.#active.has(s); }
  start() {}
  send() {}
  dispose() { this.#abort.abort(); this.status = 'done'; }

  // One step from the stream: a microstep with its transitions, then the macrostep.
  apply(step) {
    const { model } = this;
    const transitions = (step.transitions ?? []).map((t) => model.byId.get(t.source)?.transitions.find((x) => x.events.join(' ') === t.event && x.targets.map((n) => n.id).join(' ') === (t.targets ?? []).join(' '))
      ?? model.byId.get(t.source)?.transitions.find((x) => x.events.join(' ') === t.event)).filter(Boolean);
    const exited = nodes(model, step.exited);
    const entered = nodes(model, step.entered);
    const event = step.event ? { name: step.event.name, type: 'external', data: step.event.data } : undefined;
    if (transitions.length || exited.length || entered.length) this.dispatchEvent(new MicrostepEvent(this, { event, transitions, exited, entered }));
    if (step.configuration) {
      this.#active = new Set(nodes(model, step.configuration));
    } else {
      for (const s of exited) this.#active.delete(s);
      for (const s of entered) this.#active.add(s);
    }
    this.dispatchEvent(new MacrostepEvent(this, { event, configuration: this.configuration }));
  }
}
