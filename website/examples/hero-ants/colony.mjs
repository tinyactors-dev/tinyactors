// Ten ants and their field, with no server: the presence ants' world
// (website/presence/world.mjs) and their chart (visitor.scxml), run where
// this module runs. Each ant is an actor running visitor.scxml; the world
// is their I/O processor, as on the presence server. The time is a
// SimulatedClock that step() moves on, so the field holds still whenever
// nobody steps it (the hero out of view, its tab hidden) and Node.js runs
// a minute of it at once (main.mjs).
export const ANTS = 10;
export const STEP = 100; // ms of the field's time per step, as the server's tick

/**
 * `createWorld` and `chart` are passed in, since the page and Node.js reach
 * them by different paths; `emit(to, message)` gets what the world tells
 * the tabs (a trip, a greeting, a bite), `to` null for every tab.
 */
export function createColony(tinyactors, { createWorld, chart, random = Math.random, emit = () => {} }) {
  const clock = new tinyactors.SimulatedClock();
  const world = createWorld(tinyactors, { chart, clock, random, emit });
  // No country: no flag and one shared trail.
  const handles = Array.from({ length: ANTS }, (_, i) => world.join(`ant-${i + 1}`, ''));
  let busy = null;
  return {
    world, handles,
    now: () => world.host.now(),
    /** The field's time, one step on; a step already running is waited for. */
    async step(ms = STEP) {
      if (busy) return busy;
      clock.increment(ms);
      busy = world.tick().finally(() => { busy = null; });
      return busy;
    },
    async run(seconds) { for (let t = 0; t < seconds * 1000; t += STEP) await this.step(); },
    close() { world.close(); },
  };
}
