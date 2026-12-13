// Verify as a library (src/library.mjs): a project's own code, outside the
// world, asks a far end through a link, and the search finds what the
// weather does to it.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { loadWorld } from '../src/world.mjs';
import { search } from '../src/library.mjs';

const world = await loadWorld(new URL('./worlds/library/', import.meta.url).pathname);

// A project with its own clock: it asks for a count every 3 s, five in
// all, and asks again when an answer has not come in 10 s, the same count
// (a retry that is not idempotent: a lost answer gets counted twice). Each
// answer is told to the monitor.
function counting({ request, observe }) {
  let now = 0;
  let asked = 0;
  const waiting = new Map(); // ask → when it was sent
  const ask = (n) => {
    waiting.set(n, now);
    request('count', 'count').then(({ data }) => {
      if (!waiting.delete(n)) return;
      observe({ kind: 'told', key: 'count', asked, n: data.n });
    }, () => {});
  };
  return {
    async tick(ms) {
      now += ms;
      if (now % 3000 === 0 && asked < 5) ask(++asked);
      for (const [n, sent] of waiting) if (now - sent >= 10_000) ask(n);
      await new Promise((resolve) => setImmediate(resolve));
    },
  };
}

test('the search finds a count acted on twice after a lost answer, and its journal replays it', async () => {
  const found = await search(world, { seed: 1, episodes: 30, horizon: 120_000, calm: 1, application: counting });
  assert.equal(found.episodes, 30);
  assert.equal(found.findings.length, 1);
  const [finding] = found.findings;
  assert.equal(finding.promise, 'once');
  assert.match(finding.message, /^asked \d counts, and counted \d$/);
  assert.ok(finding.journal.some((entry) => entry.question === 'link network lossy' && entry.value === 'lose'), 'a lost answer is among its faults');

  // kept, it replays alone: no search, the same finding
  const replayed = await search(world, { episodes: 0, replay: [{ seed: finding.seed, journal: finding.journal }], horizon: 120_000, calm: 1, application: counting });
  assert.deepEqual(replayed.findings.map(({ promise, message }) => ({ promise, message })), [{ promise: 'once', message: finding.message }]);
});

test('a request is answered when the link delivers, never when it loses or drops; an unlinked one fails', async () => {
  const outcomes = [];
  // the network turns lossy at the first weather (5 s); then lose, drop, deliver
  const journal = [
    { question: 'weather network', value: 'lossy' },
    { question: 'link network lossy', value: 'lose' },
    { question: 'link network lossy', value: 'drop' },
    { question: 'link network lossy', value: 'deliver' },
  ];
  await search(world, {
    episodes: 0, replay: [{ seed: 1, journal }], horizon: 30_000, calm: 1,
    application: ({ request }) => {
      let now = 0;
      return {
        async tick(ms) {
          now += ms;
          if (now === 6000) {
            for (let i = 0; i < 3; i++) {
              outcomes[i] = 'pending';
              request('count', 'count').then(({ event, data }) => { outcomes[i] = `${event} ${data.n}`; }, (error) => { outcomes[i] = error.event; });
            }
            request('nowhere', 'count').then(() => { outcomes[3] = 'answered'; }, (error) => { outcomes[3] = error.event; });
          }
          await new Promise((resolve) => setImmediate(resolve));
        },
      };
    },
  });
  assert.deepEqual(outcomes, ['pending', 'pending', 'counted 2', 'error.communication'],
    'the lost one was counted and not answered, the dropped one never arrived, the third was counted second');
});

test('a guided search finds the same bug and is reproducible from its seed', async () => {
  const run = () => search(world, { strategy: 'guided', seed: 3, episodes: 30, horizon: 120_000, calm: 1, stopAtFirst: true, application: counting });
  const first = await run();
  assert.equal(first.findings.length, 1);
  assert.equal(first.findings[0].promise, 'once');
  const second = await run();
  assert.equal(second.episodes, first.episodes, 'the same seed reaches its finding after the same episodes');
  assert.deepEqual(second.findings[0].journal, first.findings[0].journal);
});
