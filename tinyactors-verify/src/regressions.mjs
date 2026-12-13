// Findings kept as regressions: each shrunk run is a file beside the world
// (`findings/<world>.<promise>.<key>.json`: the seed, the horizon, the
// chooser's journal and the run's fingerprint up to the finding), and
// every `verify fuzz` replays them first.
//
// A replay must take the recorded steps again, one for one, and make
// every recorded answer. Where it does not, the world changed since the
// run was kept (a chart, a world file, Verify's own charts): the run no
// longer says anything, so that is a harness error naming the first step
// that differs, never a pass.

import { existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { runEpisode, sameFinding } from './episode.mjs';

const slug = (text) => String(text ?? 'none').replace(/[^A-Za-z0-9_-]+/g, '-').replace(/^-|-$/g, '') || 'none';
export const findingsDir = (world) => join(world.base, 'findings');

// A shrunk run kept: its whole journal (every answer the run made, the
// simplest ones too), so a replay answers every question it asks.
export function save(world, { run }) {
  const { promise, key, message } = run.finding;
  mkdirSync(findingsDir(world), { recursive: true });
  const file = join(findingsDir(world), `${slug(world.name)}.${slug(promise)}.${slug(key)}.json`);
  if (existsSync(file)) return { file, kept: false };
  const record = { world: world.name, promise, key, message, at: run.finding.at, seed: run.seed, horizon: run.horizon,
    journal: run.journal.map(({ question, value, options }) => ({ question, value, options })), steps: run.fingerprint };
  writeFileSync(file, `${JSON.stringify(record, null, 2)}\n`);
  return { file, kept: true };
}

// This world's kept findings: [{ file, record }].
export function kept(world) {
  const dir = findingsDir(world);
  if (!existsSync(dir)) return [];
  return readdirSync(dir).filter((name) => name.endsWith('.json')).sort()
    .map((name) => ({ file: join(dir, name), record: JSON.parse(readFileSync(join(dir, name), 'utf8')) }))
    .filter(({ record }) => record.world === world.name);
}

// Replays one kept finding: { file, record, run, outcome: 'reproduced' |
// 'diverged', step, expected, got, reason }.
export async function replay(world, { file, record }, { log = () => {} } = {}) {
  const run = await runEpisode(world, { seed: record.seed, journal: record.journal, horizon: record.horizon, log });
  const result = { file, record, run };
  const steps = run.fingerprint;
  const length = Math.max(steps.length, record.steps.length);
  for (let i = 0; i < length; i++) {
    if (steps[i] === record.steps[i]) continue;
    return { ...result, outcome: 'diverged', step: i + 1, expected: record.steps[i] ?? '(no step)', got: steps[i] ?? '(no step: the run ended)' };
  }
  const asked = run.journal.length;
  if (run.diverged > 0 || asked < record.journal.length) {
    return { ...result, outcome: 'diverged', reason: `the chooser could not replay ${run.diverged + Math.max(0, record.journal.length - asked)} of the ${record.journal.length} recorded answers` };
  }
  if (!sameFinding(run.finding, record)) return { ...result, outcome: 'diverged', reason: 'the same steps ended without the finding' };
  return { ...result, outcome: 'reproduced' };
}
