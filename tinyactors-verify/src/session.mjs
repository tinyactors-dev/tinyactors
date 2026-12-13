// A person's session kept like a fuzz run (`finding.keep`): the chooser's
// journal, a person's answers in it, and the person's commands as inputs
// (src/simulation.mjs `record`), replayed from the seed, shrunk and saved
// beside the world, so every `verify fuzz` replays it first.

import { runEpisode, sameFinding } from './episode.mjs';
import { save } from './regressions.mjs';
import { shrink } from './shrink.mjs';

// Keeps the session's first finding: { file, kept }.
export async function keepSession(simulation, { shrinkEpisodes = 1000, log = () => {} } = {}) {
  const finding = simulation.found[0];
  if (!finding) throw new Error('no finding to keep');
  const { made } = await simulation.choices();
  const journal = [...made.map(({ question, value, options }) => ({ question, value, options })), ...simulation.inputs];
  const horizon = Math.max(simulation.clock.now, finding.at + 1);
  const { world, seed } = simulation;
  const run = await runEpisode(world, { seed, journal, horizon, log });
  if (!sameFinding(run.finding, finding)) {
    throw new Error(`the session replayed ${run.finding ? `to another finding (${run.finding.promise})` : 'without the finding'}`);
  }
  run.horizon = horizon;
  const shrunk = await shrink(world, run, { horizon, episodes: shrinkEpisodes, log });
  shrunk.run.horizon = horizon;
  return save(world, shrunk);
}
