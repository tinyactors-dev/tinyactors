// verify fuzz: a finding explained by everything it depends on, shrunk to
// the fewest faults that still break the same promise, kept beside the
// world, and replayed first on every later call; fixed when a changed
// chart no longer breaks the promise, a harness error when it does not
// replay on its own images, never a pass.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { cpSync, mkdtempSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { divergence, isDefault, runEpisode, sameFinding } from '../src/episode.mjs';
import { explain } from '../src/explain.mjs';
import { shrink } from '../src/shrink.mjs';
import { fuzz, fuzzCommand, report } from '../src/fuzz.mjs';
import { Runaway, Simulation } from '../src/simulation.mjs';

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
  assert.match(text, /11000 ms {2}payments took charge \[charged\]\n +11000 ms {2}charged-once took charged: watching -> broken$/);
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

test('the shrinker reaches the one fault a finding needs past faults that add questions of their own', async () => {
  // a shopper beside the order: each look asks a page and a size as well, so simplifying a look removes two questions
  const world = await loadWorld(join(SHOP, 'noisy.xml'));
  const ask = (question, value) => ({ question, value });
  const journal = [
    ask('shopper', 'look'), ask('shopper page', {event:'page.select',data:{page:3}}), ask('shopper size', {event:'size.select',data:{size:'L'}}), ask('shopper', 'look'), ask('shopper page', {event:'page.select',data:{page:2}}), ask('shopper size', {event:'size.select',data:{size:'S'}}),
    ask('shopper', 'look'), ask('shopper page', {event:'page.select',data:{page:2}}), ask('shopper size', {event:'size.select',data:{size:'L'}}), ask('shopper', 'look'), ask('shopper page', {event:'page.select',data:{page:3}}), ask('shopper size', {event:'size.select',data:{size:'S'}}),
    ask('link shop>payments lossy', 'lose'),
  ];
  const run = await runEpisode(world, { seed: 1, journal });
  assert.deepEqual(run.journal.slice(0, journal.length).map(({ question, value }) => ({ question, value })), journal, 'the hand-made journal replays as written');
  assert.equal(run.finding?.promise, 'charged-once');
  assert.equal(faults(run.journal).length, 13);
  const shrunk = await shrink(world, run);
  assert.deepEqual(faults(shrunk.journal), [['link shop>payments lossy', 'lose']], 'the lost answer is all the finding needs');
  assert.ok(shrunk.minimal, 'every remaining fault was tried');
  assert.ok(sameFinding((await runEpisode(world, { seed: 1, journal: shrunk.journal })).finding, run.finding));
});

test('a finding is kept beside the world and replayed first; a fixed chart makes it fixed and deletes its file', async () => {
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

  // a chart that still double-charges is not fixed: the changed image alone does not clear it
  const order = join(dir, 'app', 'order.scxml');
  const source = readFileSync(order, 'utf8');
  writeFileSync(order, source.replace('<scxml ', '<!-- touched -->\n<scxml '));
  const touched = await fuzz(await loadWorld(join(dir, 'lossy.xml')), { seed: 5, budget: 200 });
  assert.deepEqual(touched.failing.map((r) => [r.record.promise, r.changed]), [['charged-once', ['shop']]]);
  assert.deepEqual(readdirSync(join(dir, 'findings')), ['shop-lossy.charged-once.card.json']);

  // the order no longer retries: the kept run no longer charges twice
  writeFileSync(order, source.replaceAll('attempts &lt; 3', 'attempts &lt; 1'));
  const fixed = await fuzz(await loadWorld(join(dir, 'lossy.xml')), { seed: 5, budget: 2000 });
  assert.deepEqual(fixed.harness, []);
  assert.deepEqual(fixed.fixed.map((r) => [r.record.promise, r.changed]), [['charged-once', ['shop']]]);
  assert.deepEqual(fixed.findings, []);
  assert.ok(fixed.episodes > 1, 'a fixed finding does not stop the search');
  assert.deepEqual(readdirSync(join(dir, 'findings')), [], 'its file is deleted');
  assert.match(report(fixed), /^0 of 1 kept finding still fail:\n  fixed  charged-once \(card\)/);
  assert.match(report(fixed), /changed images \(shop\), so its file is deleted/);
});

test('a kept run that does not replay on its own images is a harness error, not a pass', async () => {
  const dir = shopCopy();
  await fuzz(await loadWorld(join(dir, 'lossy.xml')), { seed: 5, budget: 3000 });
  const file = join(dir, 'findings', 'shop-lossy.charged-once.card.json');
  const record = JSON.parse(readFileSync(file, 'utf8'));
  // the same images, but a step the run did not take: Verify or the host would not be deterministic
  const step = record.steps.findIndex((s) => s.startsWith('order '));
  const expected = record.steps[step] = `${record.steps[step]} (not taken)`;
  writeFileSync(file, JSON.stringify(record));
  const result = await fuzz(await loadWorld(join(dir, 'lossy.xml')), { budget: 2000 });
  assert.deepEqual(result.harness.map((h) => [h.outcome, h.step, h.expected]), [['diverged', step + 1, expected]]);
  assert.equal(result.episodes, 0, 'no search past a harness error');
  assert.deepEqual(readdirSync(join(dir, 'findings')), ['shop-lossy.charged-once.card.json'], 'a harness error deletes nothing');
  assert.match(report(result), /^harness error: .*shop-lossy\.charged-once\.card\.json does not replay on the images it was kept with/);

  // the world changed so that the kept fault cannot be chosen (a lossy link is failing now: no `lose`):
  // the replay never reached the finding's situation, so it is no fix, and nothing is deleted
  const lossy = join(dir, 'lossy.xml');
  writeFileSync(lossy, readFileSync(lossy, 'utf8').replace('condition="lossy"', 'condition="failing"'));
  const changed = await fuzz(await loadWorld(lossy), { budget: 200 });
  assert.deepEqual(changed.harness.map((r) => [r.outcome, r.changed]), [['diverged', ['world file']]]);
  assert.match(changed.harness[0].reason, /could not make answer 1, link shop>payments lossy: "lose"/);
  assert.deepEqual(changed.fixed, []);
  assert.deepEqual(readdirSync(join(dir, 'findings')), ['shop-lossy.charged-once.card.json']);
  assert.match(report(changed), /^harness error: .* cannot be replayed on the changed world/);
});

test('verify fuzz exits 1 for a finding, 3 for a harness error, 0 for none', () => {
  const dir = shopCopy();
  const run = (world) => spawnSync(process.execPath, [VERIFY, 'fuzz', join(dir, world), '--seed', '5', '--budget', '1000'], { encoding: 'utf8', env: { ...process.env, NODE_NO_WARNINGS: '1' } });
  const found = run('lossy.xml');
  assert.equal(found.status, 1, found.stderr);
  assert.match(found.stdout, /^1 new finding in \d+ episodes?:\n\nfinding: charged-once \(card\): the card was charged 2 times/m);
  assert.equal(run('world.xml').status, 0);
  const file = join(dir, 'findings', 'shop-lossy.charged-once.card.json');
  const record = JSON.parse(readFileSync(file, 'utf8'));
  record.steps[0] += ' (not taken)';
  writeFileSync(file, JSON.stringify(record));
  const broken = run('lossy.xml');
  assert.equal(broken.status, 3, broken.stdout);
  assert.match(broken.stdout, /step 1: expected ".* \(not taken\)"/);
  const order = join(dir, 'app', 'order.scxml');
  writeFileSync(order, readFileSync(order, 'utf8').replaceAll('attempts &lt; 3', 'attempts &lt; 1'));
  assert.equal(run('lossy.xml').status, 0, 'a fixed finding is not a failure');
});

// Lint names what the order waits for that only the world sends; the run
// shows which of them never came (a refund nobody sends; checkout and
// charged did) and which observations no monitor's transition reads
// (`audited`; `charged` is read, though charged-once takes a transition
// only for a second charge).
test('verify fuzz names the events an application waited for that never came, and the observations no monitor reads', () => {
  const dir = shopCopy();
  const edit = (file, from, to) => { const path = join(dir, file); writeFileSync(path, readFileSync(path, 'utf8').replace(from, to)); };
  edit('app/order.scxml', '<final id="paid"/>', '<state id="paid"><transition event="refund" target="failed"/></state>');
  edit('world/payments.scxml', '</transition>', '<send targetexpr="episode" event="observation"><content expr="({ kind: \'audited\', key: \'card\' })"/></send></transition>');
  const run = spawnSync(process.execPath, [VERIFY, 'fuzz', join(dir, 'world.xml'), '--seed', '5', '--budget', '1000'], { encoding: 'utf8', env: { ...process.env, NODE_NO_WARNINGS: '1' } });
  assert.equal(run.status, 0, run.stderr);
  const never = run.stdout.slice(run.stdout.indexOf('waited for and never sent'));
  assert.match(never, /^waited for and never sent in \d+ episodes? .*:\n  shop: order in paid waits for refund\n(?!  )/m);
  assert.doesNotMatch(run.stdout, /waits for (checkout|charged)/);
  assert.match(run.stdout, /observed and read by no monitor in \d+ episodes?:\n  audited \(\d+ times?\)\n$/);
});

test('a healthy link: no finding', async () => {
  // the order is paid at 1 s; the episode's first weather change comes at 300 s
  const healthy = await fuzz(await loadWorld(SHOP), { budget: 300, keep: false });
  assert.deepEqual(healthy.findings, []);
  assert.ok(healthy.episodes >= 1);
});

// A host that never goes idle (test/worlds/loop): fuzz stops that
// episode, names the chart, its actor, the event and the transition it
// repeats, keeps searching, and exits 3. A pair of actors answering each
// other at once is stopped the same way, named by the trace.
test('a host that does not go idle stops its episode with a harness finding naming the loop; the search goes on', async () => {
  const run = spawnSync(process.execPath, [VERIFY, 'fuzz', new URL('./worlds/loop/', import.meta.url).pathname, '--budget', '1000', '--no-keep'],
    { encoding: 'utf8', env: { ...process.env, NODE_NO_WARNINGS: '1' }, timeout: 60_000 });
  assert.equal(run.status, 3, run.stdout + run.stderr);
  assert.match(run.stdout, /^no new findings in ([2-9]|\d\d+) episodes/m, 'more episodes after the first stopped');
  assert.match(run.stdout, /^harness finding: the \(world\) host did not go idle: refunds \(refunds\) takes error\.execution by serving on \*, again and again/m);
  assert.equal(run.stdout.match(/^harness finding/gm).length, 1, 'once per chart and event');

  const world = await loadWorld(new URL('./worlds/loop/', import.meta.url).pathname);
  const s = await Simulation.start(world, { seed: 1 });
  s.host.actor('ledger').send('start');
  await assert.rejects(s.settle(), (error) => error instanceof Runaway && error.detail.chart === 'ledger'
    && error.detail.event === 'entry' && error.detail.transitions.includes('open on start entry')
    && error.detail.actors.includes('ledger') && error.detail.actors.includes('auditor'));
  s.close();
});

// An application on the "node" datamodel runs with the modules its world
// names (<application modules>), and fuzz replays a sample of its
// episodes: a module that keeps state between calls makes a run that does
// not replay, a harness error (exit 3), never a pass.
test('a "node" chart runs with its application\'s modules; a run that does not replay is a harness error', async () => {
  const PRICING = fileURLToPath(new URL('./worlds/pricing/', import.meta.url));
  const world = await loadWorld(PRICING);
  const run = await runEpisode(world, { seed: 3, horizon: 10_000 });
  assert.deepEqual(run.observations.filter((o) => o.kind === 'charged').map((o) => o.data.amount), [2 * 1200 + 650], 'priced by the module');
  assert.equal(await divergence(world, run, { horizon: 10_000 }), null);
  const clean = await fuzz(world, { budget: 1, horizon: 10_000, keep: false });
  assert.deepEqual(clean.nondeterministic, []);

  const { text, status, result } = await fuzzCommand(join(PRICING, 'drifting.xml'), { budget: 1, horizon: 10_000, keep: false });
  assert.equal(result.nondeterministic.length, 1);
  assert.match(result.nondeterministic[0].expected, /^observation \d+ charged order \{"amount":\d+\}$/);
  assert.equal(status, 3);
  assert.match(text, /harness error: seed 1's episode does not replay from its seed and journal/);
});
