// verify fuzz: a finding explained by everything it depends on, shrunk to
// the fewest faults that still break the same promise, kept beside the
// world, and replayed first on every later call; a kept run that no
// longer replays is a harness error, never a pass.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { cpSync, mkdtempSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { isDefault, runEpisode, sameFinding } from '../src/episode.mjs';
import { explain } from '../src/explain.mjs';
import { shrink } from '../src/shrink.mjs';
import { fuzz, report } from '../src/fuzz.mjs';

const SHOP = fileURLToPath(new URL('./worlds/shop/', import.meta.url));
const VERIFY = fileURLToPath(new URL('../bin/verify.mjs', import.meta.url));

// The shop world in a directory of its own, so kept findings go there.
function shopCopy() {
  const dir = mkdtempSync(join(tmpdir(), 'verify-shop-'));
  cpSync(SHOP, dir, { recursive: true });
  return dir;
}
const faults = (journal) => journal.filter((e) => !isDefault(e)).map((e) => [e.question, e.value]);

test('a finding is explained by every step it depends on: the lost first charge too, by names, with the chooser\'s answers', async () => {
  const run = await runEpisode(await loadWorld(join(SHOP, 'lossy.xml')), { seed: 1 });
  assert.equal(run.finding.promise, 'charged-once');
  const text = explain(run).join('\n');
  // the half that explains the bug: the first charge, whose answer the link lost
  assert.match(text, / 1000 ms {2}link shop>payments chose lose \(link shop>payments lossy\)\n +1000 ms {2}payments took charge \[charged\]\n +1000 ms {2}link shop>payments took world\.answer \[lost\]/);
  // then the retry and the second charge
  assert.match(text, /11000 ms {2}order took charge\.timeout: charging -> charging/);
  assert.match(text, /11000 ms {2}payments took charge \[charged\]\n +11000 ms {2}charged-once took observation: watching -> broken$/);
  // names, never session numbers; Verify's bookkeeping (chooser, episode) left out
  assert.doesNotMatch(text, /#\d|chooser took|episode took/);
});

test('the shrinker keeps only the faults the finding needs, and the shrunk run still breaks the same promise', async () => {
  const world = await loadWorld(join(SHOP, 'lossy.xml'));
  // seed 5 loses the first answer, then drops the retry: two faults, one more than the bug needs
  const run = await runEpisode(world, { seed: 5 });
  run.horizon = 600_000;
  assert.deepEqual(faults(run.journal), [['link shop>payments lossy', 'lose'], ['link shop>payments lossy', 'drop']]);
  const shrunk = await shrink(world, run);
  assert.deepEqual(faults(shrunk.journal), [['link shop>payments lossy', 'lose']]);
  assert.deepEqual(shrunk.journal.map((e) => e.value), ['lose'], 'nothing but the fault: the rest is the simplest answer');
  assert.ok(sameFinding(shrunk.run.finding, run.finding));
  assert.ok(shrunk.run.finding.at < run.finding.at, 'the shrunk run fails sooner');
  assert.ok(shrunk.run.fingerprint.length < run.fingerprint.length);
  // the shrunk journal replays to the same finding
  const again = await runEpisode(world, { seed: 5, journal: shrunk.journal });
  assert.ok(sameFinding(again.finding, run.finding));
});

test('a finding is kept beside the world and replayed first; a changed chart makes the replay a harness error, not a pass', async () => {
  const dir = shopCopy();
  const first = await fuzz(await loadWorld(join(dir, 'lossy.xml')), { seed: 5, budget: 3000 });
  assert.deepEqual(first.findings.map((f) => [f.finding.promise, f.saved.kept]), [['charged-once', true]], 'one new finding, kept; the same one again is not new');
  assert.deepEqual(readdirSync(join(dir, 'findings')), ['shop-lossy.charged-once.card.json']);
  assert.match(report(first), /answer 1, link shop>payments lossy: lose\n/);
  assert.match(report(first), /kept as .*shop-lossy\.charged-once\.card\.json: every verify fuzz replays it first/);

  // the next call replays it first, reports it as still failing, and searches on past it
  const second = await fuzz(await loadWorld(join(dir, 'lossy.xml')), { seed: 99, budget: 2000 });
  assert.deepEqual(second.failing.map((r) => r.record.promise), ['charged-once']);
  assert.ok(second.episodes > 1, 'a kept finding does not stop the search');
  assert.deepEqual(second.findings, [], 'the kept finding is not new');
  assert.match(report(second), /^1 of 1 kept finding still fails:\n  fails  charged-once \(card\)/);
  assert.doesNotMatch(report(second), /what it depends on/, 'a kept finding is summarized, not explained');
  // another world beside it does not replay it
  assert.equal((await fuzz(await loadWorld(join(dir, 'world.xml')), { budget: 200 })).regressions.length, 0);

  // the order no longer retries: the kept run cannot happen any more
  const order = join(dir, 'app', 'order.scxml');
  writeFileSync(order, readFileSync(order, 'utf8').replaceAll('attempts &lt; 3', 'attempts &lt; 1'));
  const changed = await fuzz(await loadWorld(join(dir, 'lossy.xml')), { seed: 5, budget: 5000 });
  assert.deepEqual(changed.findings, []);
  assert.equal(changed.episodes, 0, 'no search past a harness error');
  assert.deepEqual(changed.harness.map((h) => [h.outcome, h.expected, h.got]),
    [['diverged', 'order charge.timeout charging>charging', 'order charge.timeout charging>failed']]);
  assert.match(report(changed), /^harness error: .*shop-lossy\.charged-once\.card\.json no longer replays/);
  assert.match(report(changed), /the replay ended without the finding/);
});

test('a kept run whose answers the chooser can no longer give is a harness error', async () => {
  const dir = shopCopy();
  await fuzz(await loadWorld(join(dir, 'lossy.xml')), { seed: 5, budget: 5000 });
  // the link's question changes (another condition): the same steps, but the recorded answer cannot be given
  const lossy = join(dir, 'lossy.xml');
  writeFileSync(lossy, readFileSync(lossy, 'utf8').replace('condition="lossy"', 'condition="failing"'));
  // a world of the same name, so it replays the kept run
  const result = await fuzz(await loadWorld(lossy), { budget: 2000 });
  assert.equal(result.harness.length, 1);
  assert.deepEqual(result.findings, []);
});

test('verify fuzz exits 1 for a finding, 3 for a harness error, 0 for none', () => {
  const dir = shopCopy();
  const run = (world) => spawnSync(process.execPath, [VERIFY, 'fuzz', join(dir, world), '--seed', '5', '--budget', '1000'], { encoding: 'utf8', env: { ...process.env, NODE_NO_WARNINGS: '1' } });
  const found = run('lossy.xml');
  assert.equal(found.status, 1, found.stderr);
  assert.match(found.stdout, /^1 new finding in \d+ episodes?:\n\nfinding: charged-once \(card\): the card was charged 2 times/m);
  assert.equal(run('world.xml').status, 0);
  const order = join(dir, 'app', 'order.scxml');
  writeFileSync(order, readFileSync(order, 'utf8').replaceAll('attempts &lt; 3', 'attempts &lt; 1'));
  const broken = run('lossy.xml');
  assert.equal(broken.status, 3, broken.stdout);
  assert.match(broken.stdout, /step \d+: expected "order charge\.timeout charging>charging", got "order charge\.timeout charging>failed"/);
});

test('a healthy link: no finding', async () => {
  // the order is paid at 1 s; the episode's first weather change comes at 300 s
  const healthy = await fuzz(await loadWorld(SHOP), { budget: 300, keep: false });
  assert.deepEqual(healthy.findings, []);
  assert.ok(healthy.episodes >= 1);
});
