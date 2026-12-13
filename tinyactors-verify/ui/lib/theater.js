// Turns the stream into what the picture shows, and when. The simulation
// often takes a whole causal chain in one instant of its clock; shown as it
// comes, nobody could follow it. So each step is shown one flight after the
// step that caused it, and a message flies from the cause's actor to the
// step's actor in between. A backlog shortens the flights, so the picture
// never falls far behind the simulation.
//
// A turn a person steps (`clock.step`) is played slower still, one step at a
// a time by cause, so each wave can be read: `playing` says whether one is
// being played, and `played` fires once its last step is shown. An input
// mid-turn (an answer, an act) shows the rest of it at once: it has already
// happened in the host.
//
// Events, in the order the picture shows them: `flight` { step, from, to,
// depart, arrive }, `step` { step }, `observation` { observation },
// `finding` { finding }, `link` { change }, `played`.
const STEP_PACE = 900; // ms between the steps of a stepped turn
export class Theater extends EventTarget {
  #store;
  #shown = new Map(); // step id -> when it is shown (performance.now())
  #queue = [];
  #actorAt = new Map();
  #latest = 0;
  #stepping = false; // a `clock.step` is out: its steps play at the stepping pace
  #turnEnd = 0;      // when the stepped turn's last step is shown
  #turnStart = 0;

  constructor(store) {
    super();
    this.#store = store;
    store.addEventListener('step', (e) => this.#step(e.detail));
    store.addEventListener('finding', (e) => this.#later('finding', { finding: e.detail }, (this.#shown.get(e.detail.cause) ?? performance.now()) + 180));
    store.addEventListener('observation', (e) => this.#later('observation', { observation: e.detail }, (this.#shown.get(e.detail.cause) ?? performance.now()) + 60));
    store.addEventListener('link', (e) => this.#later('link', { change: e.detail }, performance.now()));
    store.addEventListener('world', () => { this.#queue = []; this.#shown.clear(); this.#actorAt.clear(); this.#latest = 0; this.#stepping = false; });
    store.addEventListener('turn', () => { if (this.#stepping) { this.#stepping = false; this.#later('played', {}, Math.max(this.#turnEnd, performance.now()) + 200); } });
    // an input mid-turn: the rest of the turn already happened, so it shows now, not at the pace
    store.addEventListener('command', (e) => { if (e.detail.name !== 'clock.step' && this.playing) this.#hurry(); });
  }

  get backlog() { return Math.max(0, this.#latest - performance.now()); }
  get playing() { return this.#stepping || this.#queue.some((q) => q.type === 'played'); }
  // A person steps one turn: its steps, as they stream, play one at a time.
  stepping() { this.#stepping = true; this.#turnStart = this.#turnEnd = performance.now(); }
  #hurry() {
    const now = performance.now();
    for (const q of this.#queue) q.at = Math.min(q.at, now);
    for (const [id, at] of this.#shown) if (at > now) this.#shown.set(id, now);
    if (this.#stepping && !this.#queue.some((q) => q.type === 'played')) this.#later('played', {}, now);
    this.#stepping = false; this.#turnEnd = now;
  }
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
    if (this.#stepping) {
      // in waves by cause: a step shows one pace after its cause (the turn's start for one that has none in it),
      // its flight between, so siblings move together and the turn takes as many beats as its chain is deep
      const depart = Math.max(now, causeAt !== undefined && causeAt >= this.#turnStart ? causeAt : this.#turnStart, (this.#actorAt.get(step.actor) ?? 0));
      at = depart + STEP_PACE;
      if (cause) this.#later('flight', { step, cause, from: cause.actor, to: step.actor, depart, arrive: at }, depart);
      this.#turnEnd = Math.max(this.#turnEnd, at);
    } else if (causeAt !== undefined && cause) {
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
