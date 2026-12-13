// `verify fuzz`: the world's kept findings replayed first, then episodes
// with the sampling chooser, a seed each, until a monitor reports a
// finding or the budget is spent. Each episode runs its clock deadline by
// deadline to its horizon, or until nothing is due; the episode chart
// changes each link's condition from the chooser as it goes (its weather)
// and ends at the first finding. A finding is shrunk, kept as a regression
// beside the world, and explained.

import { relative } from 'node:path';
import { isDefault, runEpisode } from './episode.mjs';
import { explain } from './explain.mjs';
import { kept, replay, save } from './regressions.mjs';
import { shrink } from './shrink.mjs';

// Answers { regressions, harness, finding, run, origin, shrunk, saved, episodes }:
// `harness` the kept findings that no longer replay; `origin` 'regression'
// (a kept finding still fails) or 'search'.
export async function fuzz(world, { seed = world.seed, budget = 5000, horizon = 600_000, shrinkEpisodes = 200, keep = true, log = () => {} } = {}) {
  const regressions = [];
  for (const finding of kept(world)) regressions.push(await replay(world, finding, { log }));
  const harness = regressions.filter((r) => r.outcome === 'diverged');
  const base = { regressions, harness, episodes: 0 };
  if (harness.length) return { ...base, finding: null };
  const failing = regressions.find((r) => r.outcome === 'reproduced');
  if (failing) {
    return { ...base, origin: 'regression', finding: failing.run.finding, run: failing.run, journal: failing.record.journal, saved: { file: failing.file, kept: false } };
  }

  const until = Date.now() + budget;
  for (let s = seed; base.episodes === 0 || Date.now() < until; s++) {
    const run = await runEpisode(world, { seed: s, horizon, log });
    run.horizon = horizon;
    base.episodes++;
    if (!run.finding) continue;
    const shrunk = await shrink(world, run, { horizon, episodes: shrinkEpisodes, log });
    shrunk.run.horizon = horizon;
    const saved = keep ? save(world, shrunk) : null;
    return { ...base, origin: 'search', finding: shrunk.run.finding, run: shrunk.run, journal: shrunk.journal, original: run, shrunk, saved };
  }
  return { ...base, finding: null };
}

const choice = (entry) => `${entry.question}: ${JSON.stringify(entry.value).replace(/^"|"$/g, '')}`;

export function report(result, { from = process.cwd() } = {}) {
  const path = (file) => (relative(from, file).startsWith('..') ? file : relative(from, file));
  const lines = [];
  for (const r of result.harness) {
    lines.push(`harness error: ${path(r.file)} no longer replays; the world changed since it was kept.`);
    lines.push(r.step ? `  step ${r.step}: expected "${r.expected}", got "${r.got}"` : `  ${r.reason}`);
    lines.push(`  the replay ${r.run.finding ? `still reported ${r.run.finding.promise}: ${r.run.finding.message}` : 'ended without the finding'}.`);
    lines.push('  Delete the file when the change was meant (the finding is fixed), or fuzz again to keep the run anew.');
  }
  if (result.harness.length) return lines.join('\n');
  const passed = result.regressions.filter((r) => r.outcome === 'reproduced').length;
  if (!result.finding) {
    return `no finding in ${result.episodes} episode${result.episodes === 1 ? '' : 's'}${result.regressions.length ? `; ${result.regressions.length} kept finding${result.regressions.length === 1 ? '' : 's'} replayed` : ''}`;
  }
  const f = result.finding;
  lines.push(`finding: ${f.promise}${f.key ? ` (${f.key})` : ''}: ${f.message}`);
  if (result.origin === 'regression') {
    lines.push(`  a kept finding still fails: ${path(result.saved.file)} (${passed} of ${result.regressions.length} kept findings fail)`);
  } else {
    const before = result.original.journal.filter((e) => !isDefault(e)).length;
    const after = result.journal.filter((e) => !isDefault(e)).length;
    lines.push(`  found by seed ${result.run.seed} in episode ${result.episodes}; shrunk from ${before} chosen fault${before === 1 ? '' : 's'} to ${after} in ${result.shrunk.episodes} replays`);
  }
  const faults = result.journal.map((entry, i) => [i + 1, entry]).filter(([, entry]) => !isDefault(entry));
  lines.push(faults.length ? '  the choices that break it (every other answer is the simplest):' : '  no choice breaks it: every answer is the simplest');
  for (const [n, entry] of faults) lines.push(`    answer ${n}, ${choice(entry)}`);
  lines.push('  what it depends on, oldest first:');
  for (const line of explain(result.run)) lines.push(`  ${line}`);
  if (result.saved?.kept) lines.push(`  kept as ${path(result.saved.file)}: every verify fuzz replays it first`);
  return lines.join('\n');
}
