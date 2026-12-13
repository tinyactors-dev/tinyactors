// Shrinking a finding: the chooser's journal of a failing run replayed
// with answers simplified, keeping each change while the same monitor
// still reports the same finding (its promise and key), until no single
// answer can be simplified any more. Past a question's last answer, and
// where it no longer offers the answer, the chooser answers the first
// option, the simplest (no fault).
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

// The journal with the answers at `indices` simplified to their question's first option.
const simplified = (journal, indices) => journal.map((e, i) => (indices.has(i) ? { ...e, value: e.options[0].value } : e));

// run: a failing runEpisode result. Answers { run, journal, episodes,
// minimal }: the smallest failing run found within `episodes` replays, and
// whether it is 1-minimal (simplifying any one of its faults loses the
// finding) or the replays ran out first.
//
// Delta debugging over the faults (answers that are not their question's
// first option): simplify a whole share of them at once, halves first,
// then quarters, down to one at a time; a share whose simplification still
// breaks the same promise is kept simplified, and the search goes on with
// what is left. The chooser matches answers by question, so a simplified
// answer that makes a chart ask fewer questions leaves the others' answers
// in place.
export async function shrink(world, run, { horizon = 600_000, episodes = 1000, known = null, log = () => {} } = {}) {
  let best = run;
  let journal = trimmed(run.journal);
  let tried = 0;
  const attempt = async (candidate) => {
    tried++;
    const replay = await runEpisode(world, { seed: run.seed, journal: candidate, horizon, known, log });
    if (!sameFinding(replay.finding, run.finding)) return false;
    const made = trimmed(replay.journal);
    if (!smaller(made, journal)) return false;
    best = replay;
    journal = made;
    return true;
  };
  let shares = 2;
  for (;;) {
    const faults = journal.flatMap((e, i) => (isDefault(e) ? [] : [i]));
    if (faults.length === 0) return { run: best, journal, episodes: tried, minimal: true };
    shares = Math.min(shares, faults.length);
    const size = Math.ceil(faults.length / shares);
    let kept = false;
    for (let from = 0; from < faults.length && !kept; from += size) {
      if (tried >= episodes) return { run: best, journal, episodes: tried, minimal: false };
      kept = await attempt(simplified(journal, new Set(faults.slice(from, from + size))));
    }
    if (kept) shares = Math.max(shares - 1, 2);
    else if (size === 1) return { run: best, journal, episodes: tried, minimal: true };
    else shares = Math.min(shares * 2, faults.length);
  }
}
