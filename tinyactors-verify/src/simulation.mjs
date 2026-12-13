// One simulation of a world: one @tinyactors/node Host on a SimulatedClock
// holding every image (each application's, Verify's runtime charts, the
// world's own), the relay as the I/O processor of every linked type, the
// core's trace read back after every settled turn, and the events the
// server streams.
//
// Verify's runtime is charts: the chooser, a link per connection, the
// episode (where observations meet monitors and findings are kept) and
// the boundary monitors. The stream's observations, findings and condition
// changes are read from the episode's steps, so no code stands between
// the charts.
//
// Every input goes through `apply` and is journalled with its time, and
// the clock only moves deadline by deadline, so a run is replayed from its
// seed and its journal (`replay`).

import { EventEmitter } from 'node:events';
import { Address, decodeTraces, Host, SimulatedClock, Spawner } from '@tinyactors/node';
import { Clock } from './clock.mjs';
import { Relay, RELAY_TYPE } from './relay.mjs';
import { acceptance, accepted } from './surface.mjs';
import { Trace } from './trace.mjs';
import { CONDITIONS } from './world.mjs';

// The runtime charts Verify spawns itself when the runtime holds them.
const BOUNDARY = ['unanswered', 'answers', 'errors'];
// What the host counts per chart, as the errors monitor's observations.
const ERRORS = [['errorsExecution', 'error.execution'], ['errorsPlatform', 'error.platform'], ['faults', 'fault']];
const FOREVER = '3153600000s'; // a century: an episode a person runs has no budget

export class Simulation extends EventEmitter {
  // world: loadWorld's; seed: the chooser's and the trace IDs' (default
  // the world's); fuzz: the episode changes the links' weather and stops at
  // its first finding, else a person sets conditions and it never stops;
  // journal: the chooser's answers to replay ([{ question, value }]), past
  // whose end it answers each question's first option.
  constructor(world, { seed = world.seed, fuzz = null, journal = null, log = () => {} } = {}) {
    super();
    this.world = world;
    this.seed = seed;
    this.chooserJournal = journal;
    this.fuzz = fuzz;
    this.log = log;
    this.closed = false;
    this.journal = [];
    this.actors = new Map(); // id → { id, name, chart, group, parent, configuration }
    this.names = new Map();  // name → id
    this.parts = new Map();  // session id → part, for the actors Verify spawned
    this.spawnedNames = new Map(); // session id → name, known at once (the trace's come a turn later)
    this.children = new Map(); // session id → the actor that asked for it (builtin `children`)
    this.links = new Map(world.links.map((link) => [link.id, { ...link, actorID: null }]));
    this.errorCounts = new Map();
    this.requests = [];
    this.clock = new SimulatedClock();
    this.time = new Clock(this);
    this.trace = new Trace({
      actorOf: (target) => this.actorOf(target),
      on: {
        actor: (actor) => this.onActor(actor),
        step: (step) => this.onStep(step),
        ended: (ended) => this.onEnded(ended),
      },
    });
    this.relay = new Relay({
      route: (from, type, sender) => this.route(from, type, sender),
      partOf: (session) => this.parts.get(String(session)) ?? this.actors.get(String(session))?.group,
      nameOf: (session) => this.spawnedNames.get(String(session)) ?? this.actors.get(String(session))?.name,
      relayed: (span, record) => this.trace.relayed(span, record),
      failed: (sendSpan, sender, linkSpan) => this.trace.failed(sendSpan, sender, linkSpan),
      notice: (text) => this.log(text),
    });
  }

  // A started simulation, settled: every part spawned, no input yet.
  static async start(world, options) {
    const simulation = new Simulation(world, options);
    await simulation.boot();
    return simulation;
  }

  address(name) {
    return Address.fromName(this.world.system, name).text;
  }

  async boot() {
    const { world } = this;
    const ioProcessors = Object.fromEntries([RELAY_TYPE, ...world.links.map((link) => link.type)].map((type) => [type, this.relay]));
    for (const builtin of world.builtins) ioProcessors[builtin.type] = this.builtin(builtin.processor);
    const images = [...world.applications.map((a) => a.image), world.runtimeImage, world.worldImage].filter(Boolean);
    this.segments = [...world.applications.map((a) => a.name), ...(world.runtimeImage ? ['verify'] : []), ...(world.worldImage ? ['world'] : [])];
    // Applications whose charts name their own system share this host:
    // a send to that system's address is the named actor's here.
    const systems = new Set(world.applications.map((a) => a.system).filter((s) => s !== world.system));
    this.host = new Host(images, {
      system: world.system,
      clock: this.clock,
      ioProcessors,
      config: { system: { ticksPerSecond: 1000, traceSeed: this.seed }, telemetry: { values: true, valueLimit: 65536, renderBytes: 262144 } },
      telemetry: (signal, data) => { if (signal === 'traces') this.requests.push(data); },
      transport: (send) => {
        const target = send.message.target;
        if (!systems.has(target.system)) { send.fail(); return; }
        const local = target.name !== undefined ? this.address(target.name) : Address.fromSession(world.system, target.session).text;
        try { this.host.send({ ...send.message, target: local }); } catch { send.fail(); }
      },
      log: (entry) => this.log(`[${entry.session}${entry.label ? ` ${entry.label}` : ''}] ${entry.text}`),
      onHandlerError: (error) => this.log(`a handler failed: ${error?.stack ?? error}`),
      onError: (actor, error) => this.log(`actor ${actor.id} faulted: ${error.message}`),
      onDone: (actor, data) => this.onDone(actor, data),
    });
    await this.host.traceConfigure({ detail: 'full', values: true });
    world.acceptance ??= world.worldImage ? await acceptance(world.worldImage) : {};

    const runtime = (chart) => world.charts[chart]?.group === 'verify';
    const spawn = (chart, name, part, params) => this.spawn(chart, name, part, params);
    const common = { chooser: this.address('chooser'), episode: this.address('episode') };
    const boundary = BOUNDARY.filter(runtime);
    const monitors = [...world.monitors.map((m) => m.name), ...boundary];
    if (runtime('chooser')) {
      const journal = this.chooserJournal && this.chooserJournal.map(({ question, value }) => ({ question, value }));
      spawn('chooser', 'chooser', 'verify', { seed: this.seed, ...(journal ? { journal } : {}) });
    }
    if (runtime('episode')) {
      this.episode = String(spawn('episode', 'episode', 'verify', {
        chooser: common.chooser,
        monitors: monitors.map((name) => this.address(name)),
        links: [...this.links.values()].map((link) => ({ name: link.id, address: this.address(`link:${link.id}`), conditions: this.fuzz ? link.conditions : [] })),
        budget: this.fuzz ? `${Math.ceil(this.fuzz.horizon / 1000)}s` : FOREVER,
        stopAtFirst: false,   // fuzz decides which finding ends a run (src/episode.mjs)
      }).id);
    }
    const may = Object.fromEntries(world.processors.filter((p) => Object.keys(p.answers).length).map((p) => [p.type, p.answers]));
    for (const name of boundary) spawn(name, name, 'verify', { ...common, ...(name === 'answers' ? { may } : {}) });
    for (const processor of world.processors) spawn(processor.chart, processor.name, processor.name, { ...common, ...processor.params });
    for (const link of this.links.values()) {
      const far = this.address(link.actor ?? link.to);
      link.actorID = String(spawn(link.chart, `link:${link.id}`, link.id, { ...common, ...link.params, name: link.id, far, condition: link.condition }).id);
    }
    for (const driver of world.drivers) {
      for (let i = 1; i <= driver.count; i++) spawn(driver.chart, driver.count > 1 ? `${driver.name}.${i}` : driver.name, driver.name, { ...common, ...driver.params });
    }
    for (const monitor of world.monitors) spawn(monitor.chart, monitor.name, monitor.name, { ...common, ...monitor.params });
    world.applications.forEach((application, segment) => {
      if (!application.actors.length) { this.host.boot(segment); return; }
      for (const actor of application.actors) spawn(actor.chart, actor.name, application.name, actor.params);
    });
    await this.settle();
  }

  // The link actor of a send of `type` from the actor `sender` of part
  // `from`: a link from that actor's name first, then from a prefix of it
  // (`phone.*`), then from its part, then from any part.
  route(from, type, sender) {
    const links = [...this.links.values()].filter((link) => link.type === type);
    const named = (l) => sender && (l.from === sender || (l.from?.endsWith('*') && sender.startsWith(l.from.slice(0, -1))));
    const link = links.find((l) => l.from === sender && sender) ?? links.find(named) ?? links.find((l) => l.from === from) ?? links.find((l) => l.from === null);
    return link && { actor: BigInt(link.actorID) };
  }

  // An actor Verify spawns, its part and name known before its first send.
  spawn(chart, name, part, params) {
    const actor = this.host.spawn(chart, { name, params });
    this.parts.set(String(actor.id), part);
    if (name) this.spawnedNames.set(String(actor.id), name);
    return actor;
  }

  // The processors a builtin names: the package's Spawner; `children`, a
  // spawner whose spawner hears `actor.done` {name, address, data} when
  // the child reaches a final state; `operator`, the host's operations on
  // an application (`restart` {application}: its actors end, and those the
  // world file names start again, from what its world processors kept).
  builtin(kind) {
    if (kind === 'spawner') return new Spawner();
    if (kind === 'children') {
      return { receive: (send) => {
        const { chart, name, params } = send.data ?? {};
        let actor;
        try {
          const group = this.world.charts[chart]?.group;
          const part = this.world.applications.some((a) => a.name === group) ? group : (this.parts.get(String(send.session)) ?? group);
          actor = this.spawn(chart, name, part, params);
        } catch { send.fail(); return; }
        this.children.set(String(actor.id), send.session);
        send.answer('spawned', { name, address: Address.fromSession(this.world.system, actor.id).text });
      } };
    }
    if (kind === 'operator') {
      return { receive: (send) => {
        if (send.event !== 'restart') { send.fail(); return; }
        this.restart(send.data?.application);
      } };
    }
    throw new Error(`no builtin processor ${kind}`);
  }

  onDone(actor, data) {
    const parent = this.children.get(String(actor.id));
    if (parent === undefined) return;
    this.children.delete(String(actor.id));
    const name = this.spawnedNames.get(String(actor.id));
    try {
      this.host.send(parent, 'actor.done', { name: name ?? null, address: Address.fromSession(this.world.system, actor.id).text, data: data ?? null });
    } catch { /* the spawner ended */ }
  }

  // The application's actors end and start again, as a server's process
  // does: what they held is gone, what the world processors kept is not.
  restart(name) {
    const application = this.world.applications.find((a) => a.name === name);
    if (!application) return;
    for (const [session, part] of [...this.parts]) {
      if (part !== application.name) continue;
      this.parts.delete(session);
      this.children.delete(session);
      try { this.host.terminate(BigInt(session)); } catch { /* ended already */ }
    }
    for (const actor of application.actors) this.spawn(actor.chart, actor.name, application.name, actor.params);
  }

  // The actor a send's target text names in this host, or undefined.
  actorOf(target) {
    const text = String(target);
    if (text.startsWith('#_scxml_')) return text.slice(8);
    if (!text.startsWith('tinyactors://')) return undefined;
    const parsed = new Address(text);
    if (parsed.system !== this.world.system && !this.world.applications.some((a) => a.system === parsed.system)) return undefined;
    if (parsed.session !== undefined) return String(parsed.session);
    return parsed.name !== undefined ? this.names.get(parsed.name) : undefined;
  }

  groupOf(actor) {
    return this.parts.get(actor.id)
      ?? (actor.parent && this.actors.get(actor.parent)?.group)
      ?? this.segments[actor.segment]
      ?? this.world.charts[actor.chart]?.group;
  }

  onActor({ id, name, chart, segment, parent, at }) {
    const actor = { id, chart, segment, parent, configuration: [] };
    if (name) { actor.name = name; this.names.set(name, id); }
    actor.group = this.groupOf(actor);
    this.actors.set(id, actor);
    const event = { type: 'actor', id, chart, group: actor.group, at };
    if (name) event.name = name;
    if (parent) event.parent = parent;
    this.emit('event', event);
  }

  onStep(step) {
    const actor = this.actors.get(step.actor);
    if (actor) actor.configuration = step.configuration;
    this.emit('event', step);
    if (step.actor === this.episode) this.fromEpisode(step);
  }

  // What the episode took: an observation (a link's condition is the
  // stream's `link`) or a finding, caused by the step that sent it.
  fromEpisode(step) {
    const name = step.event?.name;
    if (name !== 'observation' && name !== 'finding') return;
    const { kind, key, promise, message, ...rest } = step.event.data ?? {};
    const from = step.cause && this.trace.actorOfStep.get(step.cause);
    const base = { at: step.at, ...(from ? { actor: from } : {}), ...(step.cause ? { cause: step.cause } : {}) };
    if (name === 'finding') {
      this.emit('event', { type: 'finding', ...base, promise, key, message });
      return;
    }
    const link = kind === 'condition' && this.links.get(rest.link);
    if (link) {
      link.condition = rest.condition;
      this.emit('event', { type: 'link', id: link.id, condition: rest.condition, at: step.at, ...(step.cause ? { cause: step.cause } : {}) });
      return;
    }
    this.emit('event', { type: 'observation', ...base, kind, key, data: rest });
  }

  onEnded({ id, at }) {
    const actor = this.actors.get(id);
    if (actor?.name && this.names.get(actor.name) === id) this.names.delete(actor.name);
    this.actors.delete(id);
    this.emit('event', { type: 'ended', id, at });
  }

  // The host turned until it has nothing to do, and its trace read. The
  // host's error counters go to the episode as `error` observations (the
  // errors monitor's), which is more work: turn again until none is new.
  async settle() {
    for (let round = 0; round < 1000; round++) {
      await this.host.idle();
      await this.host.traceEnd();
      await this.host.idle();
      const spans = this.requests.splice(0).flatMap((bytes) => decodeTraces(bytes));
      if (spans.length) this.trace.ingest(spans, this.clock.now);
      if (!(await this.observeErrors())) return;
    }
    throw new Error('the world did not settle in 1000 rounds');
  }

  async observeErrors() {
    if (!this.episode || this.closed) return false;
    let observed = false;
    for (const chart of (await this.host.hostStats()).charts) {
      for (const [field, event] of ERRORS) {
        const key = `${chart.name} ${field}`;
        if (chart[field] <= (this.errorCounts.get(key) ?? 0)) continue;
        this.errorCounts.set(key, chart[field]);
        try {
          this.host.send(BigInt(this.episode), 'observation', { kind: 'error', key: chart.name, event, count: chart[field] });
          observed = true;
        } catch { /* the episode is over */ }
      }
    }
    return observed;
  }

  emitClock() {
    this.emit('event', { type: 'clock', ...this.time.state() });
  }

  // Moves the clock `ms` forward, deadline by deadline, so that every run
  // takes the same steps and a replay is exact.
  async advance(ms) {
    let left = ms;
    while (left > 0 && !this.closed) {
      const due = this.host.nextDeadline;
      const step = due !== undefined && due > 0 && due < left ? due : left;
      this.clock.increment(step);
      left -= step;
      await this.settle();
    }
    this.emitClock();
  }

  async advanceTo(at) {
    if (at > this.clock.now) await this.advance(at - this.clock.now);
  }

  // The chooser's answers so far, `made` [{ question, value }], and how
  // many of a replayed journal's it could not give (`diverged`).
  async choices() {
    const id = this.names.get('chooser');
    if (!id) return { made: [], diverged: 0 };
    const { variables } = await this.host.actorContext({ session: BigInt(id) });
    return { made: variables.made ?? [], diverged: variables.diverged ?? 0 };
  }

  // ---- what a person can do ----

  commands() {
    const list = [];
    for (const link of this.links.values()) {
      for (const condition of CONDITIONS) {
        if (condition === link.condition) continue;
        list.push({ name: 'link.condition', args: { link: link.id, condition }, icon: ICONS[condition], group: 'links',
          title: `${link.from ?? 'every part'} to ${link.to} (${link.type}): ${condition}`, target: link.actorID });
      }
    }
    for (const driver of this.world.drivers) {
      for (const actor of this.actors.values()) {
        if (actor.chart !== driver.chart) continue;
        for (const event of accepted(this.world.acceptance[actor.chart], actor.configuration)) {
          list.push({ name: 'driver.send', args: { actor: actor.id, event }, icon: 'hand', group: 'drivers',
            title: `${actor.name ?? driver.name}: ${event}`, target: actor.id });
        }
      }
    }
    if (this.time.running) list.push({ name: 'clock.pause', args: {}, icon: 'pause', group: 'time', title: 'Pause' });
    if (!this.time.running || this.time.speed !== 1) list.push({ name: 'clock.run', args: { speed: 1 }, icon: 'play', group: 'time', title: 'Run' });
    if (!this.time.running || this.time.speed === 1) list.push({ name: 'clock.run', args: { speed: 10 }, icon: 'fast-forward', group: 'time', title: 'Run ten times as fast' });
    if (this.host.nextDeadline !== undefined) list.push({ name: 'clock.next', args: {}, icon: 'skip-forward', group: 'time', title: `Next timer (in ${this.host.nextDeadline} ms)` });
    list.push({ name: 'rewind', args: { at: 0, before: 0 }, icon: 'history', group: 'time', title: 'Start again' });
    for (const entry of this.journal) {
      list.push({ name: 'rewind', args: { at: entry.at, before: entry.index }, icon: 'history', group: 'time', title: `Back to before ${entry.name} at ${entry.at} ms` });
    }
    return list;
  }

  // Runs `fn` after every earlier exclusive call: a person's command and
  // the running clock never turn the host at once.
  exclusive(fn) {
    const result = (this.chain ?? Promise.resolve()).then(fn);
    this.chain = result.catch(() => {});
    return result;
  }

  // One input. Rewind is the server's (it replaces the simulation).
  async apply(name, args = {}) {
    switch (name) {
      case 'link.condition': {
        const link = this.links.get(args.link);
        if (!link) throw new Error(`no link ${args.link}`);
        if (!CONDITIONS.includes(args.condition)) throw new Error(`no condition ${args.condition}`);
        this.record(name, args);
        this.host.send(BigInt(link.actorID), 'link.condition', { condition: args.condition });
        await this.settle();
        return;
      }
      case 'driver.send': {
        const actor = this.actors.get(String(args.actor));
        if (!actor || !this.world.drivers.some((d) => d.chart === actor.chart)) throw new Error(`no driver actor ${args.actor}`);
        this.record(name, args);
        this.host.send(BigInt(actor.id), args.event, args.data);
        await this.settle();
        return;
      }
      case 'clock.next': await this.time.next(); return;
      case 'clock.run': this.time.run(Number(args.speed ?? 1)); return;
      case 'clock.pause': this.time.pause(); return;
      default: throw new Error(`no command ${name}`);
    }
  }

  record(name, args) {
    this.journal.push({ index: this.journal.length, at: this.clock.now, name, args });
  }

  // A new simulation of the same world and seed with the journal's inputs
  // before index `before` (all of them when absent) replayed, its clock at
  // `at`. Its journal is the inputs it replayed.
  async replay({ at, before = this.journal.length } = {}) {
    const next = await Simulation.start(this.world, { seed: this.seed, fuzz: this.fuzz, log: this.log });
    for (const entry of this.journal.slice(0, before)) {
      if (entry.at > at) break;
      await next.advanceTo(entry.at);
      await next.apply(entry.name, entry.args);
    }
    await next.advanceTo(at);
    return next;
  }

  describe() {
    const { world } = this;
    return {
      name: world.name,
      system: world.system,
      meta: world.meta,
      applications: world.applications.map((a) => ({ name: a.name, system: a.system, charts: a.charts, meta: a.meta })),
      processors: world.processors.map((p) => ({ name: p.name, type: p.type, chart: p.chart, meta: p.meta })),
      drivers: world.drivers.map((d) => ({ name: d.name, chart: d.chart, count: d.count, meta: d.meta })),
      monitors: world.monitors.map((m) => ({ name: m.name, chart: m.chart, watches: m.watches, meta: m.meta })),
      links: [...this.links.values()].map((l) => {
        const link = { id: l.id, from: l.from, to: l.to, type: l.type, chart: l.chart, actor: l.actorID, condition: l.condition, conditions: l.conditions, meta: l.meta };
        if (l.from === null) delete link.from;
        return link;
      }),
      charts: Object.fromEntries(Object.entries(world.charts).map(([name, chart]) => [name, { source: chart.source, group: chart.group }])),
      actors: [...this.actors.values()].map(({ segment, ...actor }) => actor),
      unconnected: world.unconnected ?? [],
      clock: this.time.state(),
    };
  }

  close() {
    if (this.closed) return;
    this.closed = true;
    this.time.running = false;
    this.removeAllListeners('event');
    this.host.close();
  }
}

const ICONS = { up: 'wifi', down: 'wifi-off', slow: 'snail', failing: 'triangle-alert', lossy: 'mail-x', duplicating: 'copy', reordering: 'shuffle' };
