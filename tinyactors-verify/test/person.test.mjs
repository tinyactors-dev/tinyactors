// The person strategy: a person takes a driver over, its questions wait
// for the person's answer, time stops at each new one, and the answers go
// into the chooser's journal, so the session replays and is kept.

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { cpSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';
import { keepSession } from '../src/session.mjs';
import { fuzz } from '../src/fuzz.mjs';
import { runEpisode } from '../src/episode.mjs';

const SHOP = fileURLToPath(new URL('./worlds/shop/', import.meta.url));
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
async function until(predicate, what, ms = 20_000) {
  for (const end = Date.now() + ms; !predicate(); await sleep(20)) if (Date.now() > end) throw new Error(`waited for ${what}`);
}

// The shop whose operator snapshots every 5 s or, as asked, restarts or
// crashes it (restart.xml); `lossy`: its link may lose answers too.
async function started({ lossy = false } = {}) {
  const dir = mkdtempSync(join(tmpdir(), 'verify-person-'));
  cpSync(SHOP, dir, { recursive: true });
  const file = join(dir, 'restart.xml');
  if (lossy) writeFileSync(file, readFileSync(file, 'utf8').replace('conditions="up"', 'conditions="up lossy"'));
  const world = await loadWorld(file);
  const simulation = await Simulation.start(world, { seed: 1 });
  const events = [];
  simulation.on('event', (event) => events.push(event));
  return { world, simulation, events, operator: simulation.idOf('operator') };
}
const decisions = (events, actor) => events.filter(e => e.type === 'step' && e.actor === actor && ['crash', 'restart', 'snapshot'].includes(e.event?.name));

test('a taken driver\'s question waits for the person, with time stopped at it; the answer acts and is in the journal; the run is kept', async () => {
  const { world, simulation: s, events, operator } = await started();
  await s.apply('driver.take', { actor: operator });
  assert.ok(s.commands().some((c) => c.name === 'driver.release' && c.args.actor === operator));
  s.time.run(10);
  await until(() => events.some((e) => e.type === 'choice'), 'the operator\'s question');
  const choice = events.find((e) => e.type === 'choice');
  assert.deepEqual([choice.actor, choice.question, choice.options.map((o) => o.value), choice.at], [operator, 'operator shop', ['snapshot', 'restart', 'crash'], 5000]);
  assert.equal(s.time.running, false, 'a new question stops the clock');
  await sleep(300);
  assert.equal(s.clock.now, 5000, 'time does not go on past an open question');
  assert.deepEqual(decisions(events, operator), [], 'nothing answered the operator before the person');
  assert.deepEqual(s.commands().filter((c) => c.name === 'choice.answer').map((c) => c.args.value), ['snapshot', 'restart', 'crash']);
  assert.ok(!s.commands().some((c) => c.name === 'driver.act'), 'one way to act: take and answer');

  await s.exclusive(() => s.apply('choice.answer', { id: choice.id, value: 'crash' }));
  assert.deepEqual(events.filter((e) => e.type === 'chosen').map((e) => [e.id, e.value]), [[choice.id, 'crash']]);
  assert.deepEqual(decisions(events, operator).map((e) => e.event.name), ['crash']);
  assert.ok(events.some((e) => e.type === 'operator' && e.action === 'crash'));
  assert.equal(s.describe().choices.length, 0);
  const { made } = await s.choices();
  assert.deepEqual(made.filter((e) => e.question === 'operator shop').map((e) => [e.value, e.by]), [['crash', 'person']],
    'the operator\'s one question so far, answered by the person');

  // the crash brought the order back open: the customer's second press charges again
  await s.exclusive(() => s.apply('driver.release', { actor: operator }));
  for (let waited = 0; !s.found.length && waited < 60_000; waited += 1000) await s.advance(1000);
  assert.deepEqual(s.found.map((f) => f.promise), ['charged-once']);
  const { file, kept } = await keepSession(s);
  assert.ok(kept);
  s.close();
  const result = await fuzz(world, { budget: 0, horizon: 120_000, keep: false });
  assert.deepEqual(result.failing.map((r) => [r.file, r.record.promise]), [[file, 'charged-once']]);
  assert.deepEqual(result.failing[0].record.journal.filter((e) => e.value !== e.options[0].value).map((e) => e.value), ['crash']);
});

test('run on past an open question, the next invocation cancels it; released, only the current question is sampled and the driver acts on its own', async () => {
  const { simulation: s, events, operator } = await started();
  await s.apply('driver.take', { actor: operator });
  s.time.run(10);
  await until(() => events.filter((e) => e.type === 'choice').length === 1, 'the first question');
  s.time.run(10); // the person runs the clock on with the question open
  await until(() => events.filter((e) => e.type === 'choice').length === 2, 'the second question');
  assert.equal(s.time.running, false);
  assert.equal(s.clock.now, 10_000);
  assert.equal(s.describe().choices.length, 1);
  assert.deepEqual(decisions(events, operator), []);

  await s.exclusive(() => s.apply('driver.release', { actor: operator }));
  const chosen = events.filter((e) => e.type === 'chosen');
  assert.deepEqual(chosen.map((e) => e.id), events.filter((e) => e.type === 'choice').map((e) => e.id));
  assert.equal(decisions(events, operator).length, 1);
  assert.equal(s.describe().choices.length, 0);
  await s.advance(20_000);
  assert.equal(events.filter((e) => e.type === 'choice').length, 2, 'released, its questions are sampled');
  assert.equal(decisions(events, operator).length, 5);
  const { made } = await s.choices();
  assert.ok(made.every((e) => e.by === undefined));
  assert.equal(made.find(e => e.question === 'operator shop').value, null);
  const replay = await runEpisode(s.world, {seed: s.seed, journal: made, horizon: 10_001});
  assert.equal(replay.diverged, 0);
  assert.deepEqual(replay.steps.filter(step => step.chart === 'operator' &&
    ['snapshot','restart','crash'].includes(step.event?.name)).map(step => step.at), [10_000]);
  s.close();
});

// What a person does beside answering (here: breaking a link) is an input
// of the journal, re-issued at the same point of the replay: the session
// is kept, replays as failing, and shrinking keeps the input it needs.
test('a session that sets a link lossy and answers a question is kept, and replays as failing in fuzz', async () => {
  const { world, simulation: s, events, operator } = await started({ lossy: true });
  await s.apply('driver.take', { actor: operator });
  await s.advance(500); // before the customer's checkout at 1 s
  await s.apply('link.condition', { link: 'shop>payments', condition: 'lossy' });
  while (!events.some((e) => e.type === 'choice')) await s.advance(s.nextDeadline);
  const choice = events.find((e) => e.type === 'choice');
  await s.apply('choice.answer', { id: choice.id, value: 'snapshot' });
  await s.apply('driver.release', { actor: operator });
  for (let waited = 0; !s.found.length && waited < 60_000; waited += 1000) await s.advance(1000);
  assert.deepEqual(s.found.map((f) => f.promise), ['charged-once']);
  assert.deepEqual(s.inputs.map((e) => [e.question, e.value, e.at]),
    [['person link.condition', { name: 'link.condition', args: { link: 'shop>payments', condition: 'lossy' } }, 500]]);
  // the session's journal replays the session: the same steps at the same times
  // (the chooser's steps that hand questions to the person and back aside)
  const { made } = await s.choices();
  const replayed = await runEpisode(world, { seed: s.seed, journal: [...made, ...s.inputs], horizon: s.found[0].at + 1 });
  const line = (e, actors) => `${e.at} ${actors.get(e.actor)?.name ?? actors.get(e.actor)?.chart} ${e.event?.name} ${e.entered.join(',')}`;
  // (the listener came after the boot: from the first step past 0 ms)
  const live = events.filter((e) => e.type === 'step' && e.at > 0 && e.at <= s.found[0].at && !(e.chart === 'chooser' && ['take', 'release', 'choice.answer'].includes(e.event?.name)));
  assert.deepEqual(replayed.steps.filter((e) => e.type === 'step' && e.at > 0).map((e) => line(e, replayed.actors)), live.map((e) => line(e, s.known)));
  assert.equal(replayed.missed, 0);

  const { file, kept } = await keepSession(s);
  assert.ok(kept);
  s.close();
  const record = JSON.parse(readFileSync(file, 'utf8'));
  const faults = record.journal.filter((e) => JSON.stringify(e.value) !== JSON.stringify(e.options[0].value));
  assert.ok(faults.some((e) => e.input && e.value.args.condition === 'lossy' && e.at === 500 && typeof e.after === 'number'),
    'without the lossy link the card is charged once: the shrunk run keeps it');
  const result = await fuzz(world, { budget: 0, horizon: 120_000, keep: false });
  assert.deepEqual(result.harness, []);
  assert.deepEqual(result.failing.map((r) => [r.file, r.record.promise]), [[file, 'charged-once']]);
});
