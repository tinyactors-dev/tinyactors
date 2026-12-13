// Verify as a library: a project's own test runner searches its code
// against a world, and gets the findings as data.
//
//   import { search } from '.../tinyactors-verify/src/library.mjs';
//   const { findings } = await search(new URL('./world/', import.meta.url).pathname, {
//     episodes: 100,
//     application: async ({ request, observe }) => {
//       const host = await startTheProjectsHost({ network: adapterOver(request) });
//       return { tick: (ms) => host.advance(ms), close: () => host.close() };
//     },
//   });
//
// Each episode is a simulation of the world (src/simulation.mjs) on its
// own seed, with the weather `verify fuzz` gives its links. The world has
// the far ends (world processors, other applications), the links and the
// monitors; the project's charts run in the project's own host, with its
// code around them, started by `application` once per episode. It is
// given:
//
//   request(type, event, data, { sender })  a send of `type` through the
//       world's link of that type (the one from `sender`, else from any
//       part): a promise of the far end's answer { event, data }, settled
//       when the link delivers it, rejected (error.communication) when the
//       link refuses, never settled when it loses or drops it. A
//       project adapts its own network to it (an HTTP client's request to
//       an event and back).
//   observe(data)  an observation for the world's monitors ({ kind, key, ... }),
//       what the project's code was told, as a driver reports it.
//
// The links' weather changes every `weather` ms (default 5 s, where
// `verify fuzz` waits 300 s: a project's test covers seconds, not hours),
// with `up` weighing `calm` against each fault's 1 (default 6).
//
// `application` (given `seed` too) returns { tick(ms), close(), done? }: tick moves the project's clock by ms
// and lets its host and promises run; `done`, a promise, ends the episode
// `after` ms (default a minute) once it settles, else it runs to `horizon`. Both clocks move together, a second
// at a time (`step`). The project's host is its own: the library needs no
// datamodel or binding of it, and its timers keep its clock.
//
// The result: { episodes, findings: [{ seed, journal, promise, key, message, at }] },
// one per promise and key, the first episode that broke it. `journal` is
// the chooser's answers in that episode, the weather and each request's
// fate ([{ question, value }]). `replay`, findings kept from earlier
// searches ({ seed, journal }, the rest ignored), runs first, each with
// its journal's answers (past its end, each question's first option, the
// calmest), as `verify fuzz` replays a world's kept findings: a bug found
// once stays found in one cheap episode, while the search looks further.
import { loadWorld } from './world.mjs';
import { Simulation } from './simulation.mjs';

export async function search(world, { seed, episodes = 100, replay = [], horizon = 600_000, step = 1000, weather = 5000, calm = 6, after = 60_000, application, log = () => {} } = {}) {
  if (typeof world === 'string') world = await loadWorld(world);
  if (typeof application !== 'function') throw new Error('search: `application` starts the project for an episode');
  const first = seed ?? world.seed;
  const result = { episodes: 0, findings: [] };
  const known = new Set();
  const runs = [...replay.map((kept) => ({ seed: kept.seed, journal: kept.journal ?? [] })), ...Array.from({ length: episodes }, (_, i) => ({ seed: first + i, journal: null }))];
  for (const run of runs) {
    const { findings, journal } = await episode(world, { ...run, horizon, step, weather, calm, after, application, log });
    for (const finding of findings) {
      const key = `${finding.promise}\u0000${finding.key ?? ''}`;
      if (known.has(key)) continue;
      known.add(key);
      result.findings.push({ seed: run.seed, journal, promise: finding.promise, key: finding.key ?? null, message: finding.message, at: finding.at });
    }
    result.episodes++;
  }
  return result;
}

// One seed (and journal): the world and the project side by side until
// the horizon or the first finding. Its findings, and the chooser's answers.
async function episode(world, { seed, journal: replayed, horizon, step, weather, calm, after, application, log }) {
  const simulation = new Simulation(world, { seed, journal: replayed, fuzz: { horizon, weather, calm }, log });
  const findings = [];
  let journal = [];
  simulation.on('event', (event) => { if (event.type === 'finding') findings.push(event); });
  let project = null;
  try {
    await simulation.boot();
    const io = {
      request: (type, event, data = null, { sender = null } = {}) => new Promise((resolve, reject) => {
        // a send as the relay takes it from a host's actor, from no part of the world
        const send = {
          type, event, data, sendid: null, traceparent: null, session: null, host: null, sender,
          answer: (answered, payload) => resolve({ event: answered, data: payload ?? null }),
          fail: () => reject(Object.assign(new Error(`error.communication: ${type} ${event}`), { event: 'error.communication' })),
        };
        simulation.exclusive(async () => { if (!simulation.closed) { simulation.relay.receive(send); await simulation.settle(); } })
          .catch((error) => log(`search: ${error.stack ?? error}`));
      }),
      observe: (data) => simulation.exclusive(async () => {
        if (simulation.closed) return;
        simulation.host.send(BigInt(simulation.episode), 'observation', data);
        await simulation.settle();
      }),
    };
    project = await application({ ...io, seed });
    let end = horizon;
    project.done?.then(() => { end = Math.min(end, simulation.clock.now + after); }, () => { end = Math.min(end, simulation.clock.now + after); });
    while (!findings.length && simulation.clock.now < end && !simulation.stopped) {
      await project.tick(step);
      await simulation.exclusive(() => simulation.advance(step));
    }
    journal = (await simulation.choices()).made.map(({ question, value }) => ({ question, value }));
  } finally {
    await project?.close?.();
    simulation.close();
  }
  return { findings, journal };
}
