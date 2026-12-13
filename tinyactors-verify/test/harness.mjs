// A tiny Verify host for the charts' tests, until the loader (src/) runs
// worlds: one Host on a SimulatedClock, the relay, a spawn processor and
// the operator's restart, as AGENTS.md's contract describes them.
//
// The relay turns a send of a routed type into `link.request` for that
// type's link actor and the link's `link.answer`/`link.fail` (a send of
// type `relay`) into the sender's answer or error.communication. Nothing
// here decides an outcome.

import { readFileSync } from 'node:fs';
import { Address, compileCharts, Host, SimulatedClock } from '@tinyactors/node';

export const CHARTS = new URL('../charts/', import.meta.url);
export const WORLDS = new URL('../worlds/', import.meta.url);

// Sources by URL; a <script src> is read relative to the chart that names it.
export function compile(urls) {
  const sources = urls.map((url) => ({ name: url.pathname, text: readFileSync(url, 'utf8') }));
  return compileCharts(sources, { warningsAsErrors: false, resolver: (base, source) => readFileSync(new URL(source, new URL(base, 'file://')), 'utf8') });
}

// routes(send) -> the link actor's name for a send's type, or null (the send fails).
// operator(command, world): the operator's actions (the host's operations).
export function startWorld({ charts, system = 'support', routes, operator = () => {}, log = null }) {
  const clock = new SimulatedClock();
  const waiting = new Map();   // relay id -> {sender, sendid}
  const parents = new Map();   // session -> the actor that spawned it
  const done = [];             // [{name, data}] of top-level actors that ended
  const errors = [];           // onError and handler errors
  let next = 0;
  const world = { clock, done, errors, waiting };
  const address = (name) => Address.fromName(system, name).text;
  world.address = address;

  const relay = {
    receive(send) {
      if (send.event === 'link.answer' || send.event === 'link.fail') {
        const { id, event, data } = send.data;
        const asked = waiting.get(String(id));
        if (!asked) return;
        waiting.delete(String(id));
        try {
          if (send.event === 'link.fail') host.fail(asked.sender, asked.sendid);
          else host.send(asked.sender, event, data, { sendid: asked.sendid });
        } catch { /* the sender ended meanwhile */ }
        return;
      }
      throw new Error(`relay: ${send.event} is not the relay's`);
    },
  };
  const routed = {
    receive(send) {
      const link = routes(send);
      if (!link) throw new Error(`no link for <send type="${send.type}">`);
      const id = `r${++next}`;
      waiting.set(id, { sender: send.sender, sendid: send.sendid });
      host.send(address(link), 'link.request', { id, from: String(send.origin), type: send.type, event: send.event, data: send.data ?? null });
    },
  };
  const spawn = {
    receive(send) {
      const { chart, name, params } = send.data;
      const actor = host.spawn(chart, { name, params });
      parents.set(String(actor.id), send.sender);
      send.answer('spawned', { name, address: Address.fromSession(system, actor.id).text });
    },
  };
  const operating = { receive(send) { operator(send.event, send.data, world); } };

  const ioProcessors = { relay, spawn, operator: operating };
  for (const type of routes.types ?? []) ioProcessors[type] = routed;

  const host = new Host(charts, {
    system, clock, ioProcessors,
    log: log ?? undefined,
    onDone(actor, data) {
      const parent = parents.get(String(actor.id));
      done.push({ id: String(actor.id), data });
      if (!parent) return;
      try { host.send(parent, 'actor.done', { address: Address.fromSession(system, actor.id).text, data: data ?? null }); } catch { /* gone */ }
    },
    onError(actor, error) { errors.push({ actor: String(actor.id), message: error.message }); },
    onHandlerError(error) { errors.push({ message: String(error?.message ?? error) }); },
  });
  world.host = host;
  world.spawn = (chart, name, params) => host.spawn(chart, { name, params });

  // The host's error counters per chart, as `error` observations for the
  // episode (the errors monitor): each increase is one.
  const counted = new Map();
  world.episode = null;
  async function errorsObserved() {
    if (!world.episode) return;
    const { charts } = await host.hostStats();
    for (const c of charts) {
      for (const [field, event] of [['errorsExecution', 'error.execution'], ['errorsPlatform', 'error.platform'], ['faults', 'fault']]) {
        const key = `${c.name} ${field}`;
        if (c[field] > (counted.get(key) ?? 0)) {
          counted.set(key, c[field]);
          try { host.send(address(world.episode), 'observation', { kind: 'error', key: c.name, event, count: c[field] }); } catch { /* over */ }
        }
      }
    }
  }
  const settle = async () => { await host.idle(); await errorsObserved(); await host.idle(); };

  // Runs until `until()` or `ms` of simulated time passed, a deadline at a time.
  world.run = async (ms, until = () => false) => {
    const end = clock.now + ms;
    await settle();
    while (!until() && clock.now < end) {
      const due = host.nextDeadline;
      const step = due === undefined ? end - clock.now : Math.max(1, Math.min(due, end - clock.now));
      clock.increment(step);
      await settle();
    }
  };
  world.context = async (name) => (await host.actor(name).context()).variables;
  world.state = async (name) => (await host.actor(name).state()).value;
  return world;
}
