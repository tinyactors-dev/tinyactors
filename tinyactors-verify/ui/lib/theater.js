// Turns the stream into what the picture shows, and when. The simulation
// often takes a whole causal chain in one instant of its clock; shown as it
// comes, nobody could follow it. So each step is shown one flight after the
// step that caused it, and a message flies from the cause's actor to the
// step's actor in between. A backlog shortens the flights, so the picture
// never falls far behind the simulation.
//
// Events, in the order the picture shows them: `flight` { step, from, to,
// depart, arrive }, `step` { step }, `observation` { observation },
// `finding` { finding }, `link` { change }.
export class Theater extends EventTarget {
  #store;
  #shown = new Map(); // step id -> when it is shown (performance.now())
  #queue = [];
  #actorAt = new Map();
  #latest = 0;

  constructor(store) {
    super();
    this.#store = store;
    store.addEventListener('step', (e) => this.#step(e.detail));
    store.addEventListener('finding', (e) => this.#later('finding', { finding: e.detail }, (this.#shown.get(e.detail.cause) ?? performance.now()) + 180));
    store.addEventListener('observation', (e) => this.#later('observation', { observation: e.detail }, (this.#shown.get(e.detail.cause) ?? performance.now()) + 60));
    store.addEventListener('link', (e) => this.#later('link', { change: e.detail }, performance.now()));
    store.addEventListener('world', () => { this.#queue = []; this.#shown.clear(); this.#actorAt.clear(); this.#latest = 0; });
  }

  get backlog() { return Math.max(0, this.#latest - performance.now()); }
  shownAt(stepID) { return this.#shown.get(stepID); }

  #travel() {
    const lag = this.backlog;
    return lag > 3000 ? 110 : lag > 1500 ? 260 : lag > 600 ? 420 : 620;
  }

  #step(step) {
    const now = performance.now();
    const causeAt = step.cause ? this.#shown.get(step.cause) : undefined;
    const cause = step.cause ? this.#store.steps.get(step.cause) : undefined;
    let at = now;
    if (causeAt !== undefined && cause) {
      const depart = Math.max(now, causeAt);
      at = depart + this.#travel();
      at = Math.max(at, (this.#actorAt.get(step.actor) ?? 0) + 40);
      this.#later('flight', { step, cause, from: cause.actor, to: step.actor, depart, arrive: at }, depart);
    } else {
      at = Math.max(at, (this.#actorAt.get(step.actor) ?? 0) + 40);
    }
    this.#actorAt.set(step.actor, at);
    this.#shown.set(step.id, at);
    if (this.#shown.size > 6000) this.#shown.delete(this.#shown.keys().next().value);
    this.#later('step', { step }, at);
  }

  #later(type, detail, at) {
    this.#latest = Math.max(this.#latest, at);
    const item = { type, detail, at };
    let i = this.#queue.length;
    while (i > 0 && this.#queue[i - 1].at > at) i--;
    this.#queue.splice(i, 0, item);
  }

  tick(now) {
    while (this.#queue.length && this.#queue[0].at <= now) {
      const { type, detail } = this.#queue.shift();
      this.dispatchEvent(new CustomEvent(type, { detail }));
    }
  }
}
