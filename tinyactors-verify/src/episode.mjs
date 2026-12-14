// One episode of a world, run to its first finding or its horizon, with
// everything the explanation, the shrinker and a replay need: every step,
// every actor's name, every observation, the chooser's journal (each
// answer with the options it was chosen from), and the run's fingerprint
// up to the finding.

import { Runaway, Simulation } from './simulation.mjs';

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
// diverged, fingerprint, at, runaway }: `runaway` the Runaway's detail
// when a host did not go idle (src/simulation.mjs, RUNAWAY), which ends
// the episode there, without a finding.
// A journal's inputs (a person's commands, `input: true`, src/simulation.mjs
// `record`) are re-issued at their simulated time; one whose run has not
// taken as many steps by then as the run it was recorded in counts in
// `diverged` and in `missed`. The returned journal is the chooser's answers, then the
// inputs as given (a dropped one's value null).
// known: keys (fuzz's keyOf) of findings to run past, so the episode's
// finding is the first one not in it.
export async function runEpisode(world, { seed = world.seed, journal = null, horizon = 600_000, known = null, log = () => {} } = {}) {
  const inputs = (journal ?? []).filter((entry) => entry.input);
  const simulation = new Simulation(world, { seed, journal: journal && journal.filter((entry) => !entry.input), fuzz: { horizon }, log });
  let next = 0;
  let missed = 0;
  const issue = async () => {
    while (next < inputs.length && inputs[next].at <= simulation.clock.now) {
      const { value, after } = inputs[next++];
      if (value === null) continue;
      if (simulation.stepCount !== after) missed++;
      try { await simulation.apply(value.name, value.args); } catch { missed++; }
    }
  };
  const steps = [];
  const actors = new Map();
  const observations = [];
  const asked = [];
  const prints = [];
  let finding = null;
  let runaway = null;
  simulation.on('event', (event) => {
    if (event.type === 'actor') actors.set(event.id, { name: event.name, chart: event.chart, group: event.group, ...(event.parent ? { parent: event.parent } : {}) });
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
    try {
      await simulation.boot();
      await issue();
      while (!finding && simulation.clock.now < horizon && (simulation.nextDeadline !== undefined || next < inputs.length)) {
        const toInput = next < inputs.length ? inputs[next].at - simulation.clock.now : Infinity;
        await simulation.advance(Math.min(simulation.nextDeadline ?? Infinity, horizon - simulation.clock.now, toInput) || 1);
        await issue();
      }
    } catch (error) {
      if (!(error instanceof Runaway)) throw error;
      runaway = error.detail;
      finding = null;
    }
    // a runaway run is not replayed or shrunk: no journal
    const { made, diverged } = runaway ? { made: [], diverged: 0 } : await simulation.choices();
    return {
      storySpec: world.presentation?.story, seed, finding, runaway, steps, actors, observations, diverged: diverged + missed, missed, fingerprint: prints, at: simulation.clock.now,
      // each answer with the options it was chosen from (the chooser keeps
      // them: the trace's copy of a large event's data is cut short)
      journal: [...made.map((entry, i) => ({ question: entry.question, value: entry.value, options: entry.options ?? asked[i]?.options ?? [] })), ...inputs],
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

// Where a run, replayed from its seed and journal, takes another way: the
// first step or observation that differs, `{ at, expected, got }`, or
// null when the replay takes every step again with the same values. What
// a "node" chart's engine or an unwrapped processor reads of real time or
// randomness shows up here (the proposal's "Determinism").
export async function divergence(world, run, { horizon = 600_000, known = null, log = () => {} } = {}) {
  const again = await runEpisode(world, { seed: run.seed, journal: run.journal, horizon, known, log });
  const lines = (r) => [...r.fingerprint, ...r.observations.map((o) => `observation ${o.at} ${o.kind} ${o.key} ${JSON.stringify(o.data)}`)];
  const expected = lines(run), got = lines(again);
  for (let i = 0; i < Math.max(expected.length, got.length); i++) {
    if (expected[i] !== got[i]) return { at: i + 1, expected: expected[i] ?? '(nothing: the run had ended)', got: got[i] ?? '(nothing: the replay ended)' };
  }
  return null;
}
