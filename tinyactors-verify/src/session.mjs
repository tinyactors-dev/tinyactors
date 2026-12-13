// A person's session kept like a fuzz run (`finding.keep`): the chooser's
// journal, a person's answers in it, replayed from the seed, shrunk and
// saved beside the world, so every `verify fuzz` replays it first.

import { runEpisode, sameFinding } from './episode.mjs';
import { save } from './regressions.mjs';
import { shrink } from './shrink.mjs';

// The commands a session may hold and still replay from the chooser's
// journal alone: who holds a driver changes who answers, not what.
export const REPLAYABLE = new Set(['driver.take', 'driver.release', 'choice.answer']);

// Why the session cannot be kept, or null.
export function unkeepable(simulation) {
  if (!simulation.found.length) return 'no finding to keep';
  const others = [...new Set(simulation.journal.map((entry) => entry.name).filter((name) => !REPLAYABLE.has(name)))];
  if (others.length) return `the session's ${others.join(', ')} are not in the chooser's journal, so it would not replay`;
  return null;
}

// Keeps the session's first finding: { file, kept }.
export async function keepSession(simulation, { shrinkEpisodes = 1000, log = () => {} } = {}) {
  const why = unkeepable(simulation);
  if (why) throw new Error(why);
  const finding = simulation.found[0];
  const { made } = await simulation.choices();
  const journal = made.map(({ question, value, options }) => ({ question, value, options }));
  const horizon = Math.max(simulation.clock.now, finding.at + 1);
  const { world, seed } = simulation;
  const run = await runEpisode(world, { seed, journal, horizon, log });
  if (!sameFinding(run.finding, finding)) {
    throw new Error(`the session's answers replayed ${run.finding ? `to another finding (${run.finding.promise})` : 'without the finding'}`);
  }
  run.horizon = horizon;
  const shrunk = await shrink(world, run, { horizon, episodes: shrinkEpisodes, log });
  shrunk.run.horizon = horizon;
  return save(world, shrunk);
}
