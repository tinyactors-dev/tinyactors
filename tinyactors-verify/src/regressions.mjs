// Findings kept as regressions: each shrunk run is a file beside the world
// (`findings/<world>.<promise>.<key>.json`: the seed, the horizon, the
// chooser's journal and the run's fingerprint up to the finding), and
// every `verify fuzz` replays them first.
//
// A record keeps the hash of every image the run had (each application's,
// Verify's runtime charts, the world's, and the world file with its links
// and conditions). A replay on the same images must
// take the recorded steps again, one for one, make every recorded answer
// and break the same promise; where it does not, Verify or the host is not
// deterministic, a harness error naming the first step that differs, never
// a pass. On changed images (a chart was fixed) the replay is judged by
// its promise alone: still broken is `reproduced`, no longer broken is
// `fixed`, and its file is then deleted by whoever reads the report. A
// record without hashes (kept before they were) counts as changed.

import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { isDefault, runEpisode, sameFinding } from './episode.mjs';

const slug = (text) => String(text ?? 'none').replace(/[^A-Za-z0-9_-]+/g, '-').replace(/^-|-$/g, '') || 'none';
export const findingsDir = (world) => join(world.base, 'findings');

// The images a run of this world loads, each by its SHA-256.
export function imageHashes(world) {
  const hash = (image) => createHash('sha256').update(image).digest('hex');
  const out = {};
  for (const application of world.applications) out[application.name] = hash(application.image);
  if (world.runtimeImage) out.verify = hash(world.runtimeImage);
  if (world.worldImage) out.world = hash(world.worldImage);
  out['world file'] = hash(readFileSync(world.file));
  return out;
}

// A shrunk run kept: its whole journal (every answer the run made, the
// simplest ones too), so a replay answers every question it asks.
export function save(world, { run }) {
  const { promise, key, message } = run.finding;
  mkdirSync(findingsDir(world), { recursive: true });
  const file = join(findingsDir(world), `${slug(world.name)}.${slug(promise)}.${slug(key)}.json`);
  if (existsSync(file)) return { file, kept: false };
  const record = { world: world.name, promise, key, message, at: run.finding.at, seed: run.seed, horizon: run.horizon, images: imageHashes(world),
    journal: run.journal.map(({ question, value, options, input, at, after }) => (input ? { question, value, options, input, at, after } : { question, value, options })), steps: run.fingerprint };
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
// 'fixed' | 'diverged', changed (the parts whose image changed), step,
// expected, got, reason }.
export async function replay(world, { file, record }, { log = () => {} } = {}) {
  const run = await runEpisode(world, { seed: record.seed, journal: record.journal, horizon: record.horizon, log });
  const now = imageHashes(world);
  const changed = record.images ? Object.keys({ ...now, ...record.images }).filter((part) => now[part] !== record.images[part]).sort() : Object.keys(now);
  const result = { file, record, run, changed };
  if (changed.length) {
    if (sameFinding(run.finding, record)) return { ...result, outcome: 'reproduced' };
    // a fix is judged only on a replay that made every fault the kept run
    // made (each answer that is not its question's first option): one the
    // chooser could not follow that far never reached the finding's
    // situation, and says nothing about a fix. Past the last fault every
    // answer is the simplest anyway, so a run that asks less there is fine.
    const same = (a, b) => a && b && a.question === b.question && JSON.stringify(a.value) === JSON.stringify(b.value);
    // A person's input (`input`) must have come at the step it came in the
    // kept run, for the same reason.
    const answers = (journal) => journal.filter((entry) => !entry.input);
    const kept = answers(record.journal);
    const made = answers(run.journal);
    const missed = kept.findIndex((entry, i) => !isDefault(entry) && !same(made[i], entry));
    if (missed >= 0) {
      const got = made[missed];
      return { ...result, outcome: 'diverged', reason: `on the changed images (${changed.join(', ')}) the replay could not make answer ${missed + 1}, ${kept[missed].question}: ${JSON.stringify(kept[missed].value)} (it was asked ${got ? `${got.question}: ${JSON.stringify(got.value)}` : 'nothing'}), so it cannot tell whether the finding is fixed` };
    }
    if (run.missed > 0) {
      return { ...result, outcome: 'diverged', reason: `on the changed images (${changed.join(', ')}) ${run.missed} of the person's inputs came at another step than in the kept run, so it cannot tell whether the finding is fixed` };
    }
    return { ...result, outcome: 'fixed' };
  }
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
