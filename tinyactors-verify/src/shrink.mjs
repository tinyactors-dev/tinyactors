// Shrinking a finding: the chooser's journal of a failing run replayed
// with answers removed or simplified, keeping each change while the same
// monitor still reports the same finding (its promise and key), until no
// change keeps it. Past a journal's end, and where a question no longer
// matches, the chooser answers the first option, the simplest (no fault).
//
// A journal is smaller when it has fewer answers that are not their
// question's first option, then when it is shorter. What is kept is the
// journal the replay really made (its trailing first options dropped), so
// the shrunk run replays exactly.

import { isDefault, runEpisode, sameFinding } from './episode.mjs';

const size = (journal) => [journal.filter((e) => !isDefault(e)).length, journal.length];
const smaller = (a, b) => size(a)[0] < size(b)[0] || (size(a)[0] === size(b)[0] && size(a)[1] < size(b)[1]);

// A run's journal without its trailing first options, which a replay gives anyway.
export function trimmed(journal) {
  let end = journal.length;
  while (end > 0 && isDefault(journal[end - 1])) end--;
  return journal.slice(0, end);
}

// Every simpler journal to try, the biggest steps first: a prefix, one
// answer removed, one answer simplified to its first option.
function candidates(journal) {
  const out = [];
  for (let keep = 0; keep < journal.length; keep = keep === 0 ? 1 : keep * 2) out.push(journal.slice(0, keep));
  journal.forEach((_, i) => out.push([...journal.slice(0, i), ...journal.slice(i + 1)]));
  journal.forEach((entry, i) => {
    if (!isDefault(entry)) out.push(journal.map((e, j) => (j === i ? { ...e, value: e.options[0].value } : e)));
  });
  return out;
}

// run: a failing runEpisode result. Answers { run, journal, episodes }:
// the smallest failing run found within `episodes` replays.
export async function shrink(world, run, { horizon = 600_000, episodes = 200, known = null, log = () => {} } = {}) {
  let best = run;
  let journal = trimmed(run.journal);
  let tried = 0;
  for (let improved = true; improved && tried < episodes;) {
    improved = false;
    for (const candidate of candidates(journal)) {
      if (!smaller(candidate, journal)) continue;
      if (++tried > episodes) break;
      const replay = await runEpisode(world, { seed: run.seed, journal: candidate, horizon, known, log });
      if (!sameFinding(replay.finding, run.finding)) continue;
      const made = trimmed(replay.journal);
      if (!smaller(made, journal)) continue;
      best = replay;
      journal = made;
      improved = true;
      break;
    }
  }
  return { run: best, journal, episodes: tried };
}
