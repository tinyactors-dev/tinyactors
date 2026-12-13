// `verify fuzz`: the world's kept findings replayed first, then episodes
// with the sampling chooser, a seed each, until a monitor reports a
// the budget is spent. Each episode runs its clock deadline by
// deadline to its horizon, or until nothing is due; the episode chart
// changes each link's condition from the chooser as it goes (its weather).
// Each new finding is shrunk, kept as a regression beside the world, and
// explained; the search goes on to its budget.

import { relative } from 'node:path';
import { divergence, isDefault, runEpisode } from './episode.mjs';
import { explain } from './explain.mjs';
import { rmSync } from 'node:fs';
import { awaited, describe as describeMissing, missing, readers, seen, tally } from './missing.mjs';
import { describe as describeUnconnected, unconnected } from './surface.mjs';
import { harnessText } from './simulation.mjs';
import { loadWorld } from './world.mjs';
import { kept, replay, save } from './regressions.mjs';
import { shrink } from './shrink.mjs';

// Answers { regressions, harness, failing, fixed, findings, episodes }:
// `harness` the kept findings that do not replay on their own images (no
// search then: the run is not deterministic); `failing` the kept ones that
// still fail; `fixed` the ones a changed image fixed (their files deleted);
// `findings` the new ones, each { finding, run, journal, original, shrunk,
// saved }. A finding is new when no kept or earlier finding has its
// promise and key; an episode runs past the ones it knows, so a known bug
// does not hide another. The search runs to the budget. `missing` names
// what its episodes never did (src/missing.mjs): the events the
// applications wait for (`world.awaited`) that never arrived, and the
// observations no monitor reads (`world.read`).
export async function fuzz(world, { seed = world.seed, budget = 5000, horizon = 600_000, shrinkEpisodes = 1000, keep = true, log = () => {} } = {}) {
  const regressions = [];
  for (const finding of kept(world)) regressions.push(await replay(world, finding, { log }));
  const harness = regressions.filter((r) => r.outcome === 'diverged');
  const failing = regressions.filter((r) => r.outcome === 'reproduced');
  const fixed = regressions.filter((r) => r.outcome === 'fixed');
  if (keep) for (const r of fixed) rmSync(r.file, { force: true });
  const result = { regressions, harness, failing, fixed, findings: [], runaways: [], nondeterministic: [], episodes: 0, missing: null };
  if (harness.length) return result;

  const known = new Set(failing.map((r) => keyOf(r.record)));
  const searched = seen();
  const until = Date.now() + budget;
  for (let s = seed; result.episodes === 0 || Date.now() < until; s++) {
    const run = await runEpisode(world, { seed: s, horizon, known, log });
    run.horizon = horizon;
    result.episodes++;
    tally(searched, run);
    // a host that did not go idle: the harness's finding, once per chart and event; the search goes on
    if (run.runaway) {
      if (!result.runaways.some((r) => r.chart === run.runaway.chart && r.event === run.runaway.event)) result.runaways.push({ ...run.runaway, seed: s });
      continue;
    }
    // a sample replayed (the first, then every REPLAY_EVERY-th): one that takes another way is the harness's
    if ((result.episodes - 1) % REPLAY_EVERY === 0) {
      const diverged = await divergence(world, run, { horizon, known, log });
      if (diverged) { result.nondeterministic.push({ seed: s, ...diverged }); continue; }
    }
    if (!run.finding) continue;
    const shrunk = await shrink(world, run, { horizon, episodes: shrinkEpisodes, known, log });
    shrunk.run.horizon = horizon;
    known.add(keyOf(run.finding));
    const saved = keep ? save(world, shrunk) : null;
    result.findings.push({ finding: shrunk.run.finding, run: shrunk.run, journal: shrunk.journal, original: run, shrunk, saved });
  }
  result.missing = missing({ awaited: world.awaited, read: world.read }, searched);
  return result;
}

// Episodes replayed to check that a run follows from its seed and journal.
export const REPLAY_EVERY = 10;

// What makes a finding the same one: its promise and its key.
export const keyOf = (finding) => `${finding.promise}\u0000${finding.key ?? ''}`;

const choice = (entry) => `${entry.question}: ${JSON.stringify(entry.value).replace(/^"|"$/g, '')}`;

export function report(result, { from = process.cwd() } = {}) {
  const path = (file) => (relative(from, file).startsWith('..') ? file : relative(from, file));
  const lines = [];
  for (const r of result.harness) {
    const changed = r.changed?.length > 0;
    lines.push(changed
      ? `harness error: ${path(r.file)} cannot be replayed on the changed world: its run asks other questions now.`
      : `harness error: ${path(r.file)} does not replay on the images it was kept with: the host or Verify is not deterministic.`);
    lines.push(r.step ? `  step ${r.step}: expected "${r.expected}", got "${r.got}"` : `  ${r.reason}`);
    lines.push(`  the replay ${r.run.finding ? `still reported ${r.run.finding.promise}: ${r.run.finding.message}` : 'ended without the finding'}.`);
    lines.push(changed
      ? '  Fuzz without it (move it away) to find the finding again on this world and keep the new run; delete it when the finding is gone.'
      : '  Report it: a run must replay exactly on the same images.');
  }
  if (result.harness.length) return lines.join('\n');
  const kept = result.regressions.length;
  if (kept) {
    lines.push(`${result.failing.length} of ${kept} kept finding${kept === 1 ? '' : 's'} still fail${result.failing.length === 1 ? 's' : ''}:`);
    for (const r of result.regressions) lines.push(`  ${r.outcome === 'reproduced' ? 'fails' : 'fixed'}  ${r.record.promise} (${r.record.key}): ${path(r.file)}`);
    if (result.fixed.length) lines.push(`  a fixed finding no longer breaks its promise on the changed images (${[...new Set(result.fixed.flatMap((r) => r.changed))].join(', ')}), so its file is deleted`);
  }
  const n = result.findings.length;
  lines.push(`${n ? n : 'no'} new finding${n === 1 ? '' : 's'} in ${result.episodes} episode${result.episodes === 1 ? '' : 's'}${n ? ':' : ''}`);
  for (const found of result.findings) {
    const f = found.finding;
    lines.push('', `finding: ${f.promise}${f.key ? ` (${f.key})` : ''}: ${f.message}`);
    const before = found.original.journal.filter((e) => !isDefault(e)).length;
    const after = found.journal.filter((e) => !isDefault(e)).length;
    lines.push(`  found by seed ${found.run.seed}; shrunk from ${before} chosen fault${before === 1 ? '' : 's'} to ${after} in ${found.shrunk.episodes} replays${found.shrunk.minimal ? '; simplifying any one of them loses the finding' : ', when the replays ran out: it may shrink further'}`);
    const faults = found.journal.map((entry, i) => [i + 1, entry]).filter(([, entry]) => !isDefault(entry));
    lines.push(faults.length ? '  the choices that break it (every other answer is the simplest):' : '  no choice breaks it: every answer is the simplest');
    for (const [i, entry] of faults) lines.push(`    answer ${i}, ${choice(entry)}`);
    lines.push('  what it depends on, oldest first:');
    for (const line of explain(found.run)) lines.push(`  ${line}`);
    if (found.saved?.kept) lines.push(`  kept as ${path(found.saved.file)}: every verify fuzz replays it first`);
  }
  for (const r of result.nondeterministic) {
    lines.push('', `harness error: seed ${r.seed}'s episode does not replay from its seed and journal: at line ${r.at} of its steps and observations it ran`);
    lines.push(`    ${r.expected}`, '  and the replay', `    ${r.got}`);
    lines.push('  A chart or a module that reads real time or randomness (a "node" chart runs in the host\'s own engine), or an unwrapped processor, makes runs that cannot be replayed or shrunk.');
  }
  for (const r of result.runaways) {
    lines.push('', harnessText(r));
  }
  if (result.missing) {
    const named = describeMissing(result.missing, result.episodes);
    if (named.length) lines.push('', ...named);
  }
  return lines.join('\n');
}

// `verify fuzz <world>` as a function, for the command and the MCP tool
// (src/mcp.mjs): the world loaded and checked (the sends no link serves,
// the events its applications wait for, the observations monitors read),
// searched, and reported. Answers { notes, text, status, result }: `notes`
// the lines the command writes to standard error (`verify: no far end:
// ...`, or why the world did not load), `text` the report it writes to
// standard output, `status` its exit status (1 a finding or a kept one
// that still fails, 3 a harness error or a host that did not go idle, 0 none; 1 a world that does not
// load).
export async function fuzzCommand(path, { seed, budget = 5000, horizon = 600_000, keep = true, log = () => {} } = {}) {
  let world;
  try {
    world = await loadWorld(path);
    world.unconnected = await unconnected(world);
    world.awaited = await awaited(world);
    world.read = await readers(world);
  } catch (error) {
    return { notes: [`verify: ${error.message}`], text: '', status: 1, result: null };
  }
  const notes = describeUnconnected(world.unconnected).map((line) => `verify: no far end: ${line}`);
  const result = await fuzz(world, { seed: seed ?? world.seed, budget, horizon, keep, log });
  const status = result.harness.length || result.runaways.length || result.nondeterministic.length ? 3 : result.failing.length || result.findings.length ? 1 : 0;
  return { notes, text: report(result), status, result };
}
