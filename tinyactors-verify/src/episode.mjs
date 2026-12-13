// One episode of a world, run to its first finding or its horizon, with
// everything the explanation, the shrinker and a replay need: every step,
// every actor's name, every observation, the chooser's journal (each
// answer with the options it was chosen from), and the run's fingerprint
// up to the finding.

import { Simulation } from './simulation.mjs';

// The run as steps a replay must take again: each actor by its name, the
// event it took and the states it left and entered (no ids, no times).
export function fingerprint(step, actors) {
  return `${label(actors.get(step.actor), step.actor)} ${step.event?.name ?? '(start)'} ${step.exited.join(',')}>${step.entered.join(',')}`;
}

// An actor as a person names it: its name (a link by its id), else its chart and session.
export function label(actor, id) {
  if (!actor) return `#${id}`;
  if (actor.name?.startsWith('link:')) return `link ${actor.name.slice(5)}`;
  return actor.name ?? `${actor.chart}#${id}`;
}

// Answers { seed, finding, steps (in order), actors, observations, journal,
// diverged, fingerprint, at }.
// known: keys (fuzz's keyOf) of findings to run past, so the episode's
// finding is the first one not in it.
export async function runEpisode(world, { seed = world.seed, journal = null, horizon = 600_000, known = null, log = () => {} } = {}) {
  const simulation = new Simulation(world, { seed, journal, fuzz: { horizon }, log });
  const steps = [];
  const actors = new Map();
  const observations = [];
  const asked = [];
  const prints = [];
  let finding = null;
  simulation.on('event', (event) => {
    if (event.type === 'actor') actors.set(event.id, { name: event.name, chart: event.chart, group: event.group });
    else if (event.type === 'observation') observations.push(event);
    else if (event.type === 'finding' && !finding && !known?.has(`${event.promise}\u0000${event.key ?? ''}`)) finding = event;
    else if (event.type === 'operator') {
      // the operator's action as a step of the run: what it caused, and
      // where the restored actors' state came from
      steps.push({ ...event, type: 'operator', id: `operator.${steps.length}`, actor: event.cause && steps.find((s) => s.id === event.cause)?.actor, exited: [], entered: [], transitions: [], sends: [] });
      if (!finding) prints.push(`operator ${event.action} ${event.application}`);
    }
    else if (event.type === 'step') {
      steps.push(event);
      if (!finding) prints.push(fingerprint(event, actors));
      if (event.chart === 'chooser' && event.event?.name === 'choose') asked.push(event.event.data ?? {});
    }
  });
  try {
    await simulation.boot();
    while (!finding && simulation.clock.now < horizon && simulation.nextDeadline !== undefined) {
      await simulation.advance(Math.min(simulation.nextDeadline, horizon - simulation.clock.now) || 1);
    }
    const { made, diverged } = await simulation.choices();
    return {
      seed, finding, steps, actors, observations, diverged, fingerprint: prints, at: simulation.clock.now,
      // each answer with the options it was chosen from (the chooser keeps
      // them: the trace's copy of a large event's data is cut short)
      journal: made.map((entry, i) => ({ question: entry.question, value: entry.value, options: entry.options ?? asked[i]?.options ?? [] })),
    };
  } finally {
    simulation.close();
  }
}

// Whether an answer is its question's simplest: the first option, which by
// the chooser's convention is no fault (deliver, up).
export const isDefault = (entry) => entry.options.length > 0 && JSON.stringify(entry.value) === JSON.stringify(entry.options[0].value);

// Whether two findings are the same promise broken for the same key.
export const sameFinding = (a, b) => !!a && !!b && a.promise === b.promise && a.key === b.key;
