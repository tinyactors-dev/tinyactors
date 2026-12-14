// One simulation of a world: @tinyactors/node Hosts on one SimulatedClock:
// the world host (Verify's runtime charts, the world's own, and the
// applications of the world's system) and one per other application
// system, so the operator restarts such an application from its snapshot
// while the world around it goes on. Every host holds every image in the
// same order, and each spawns only its own parts' charts, so session ids
// never collide. The
// relay is the I/O processor of every linked type in every host, the
// transport carries a send between systems, the core's trace of every
// host is read back after every settled turn, and the simulation emits
// the events the server streams.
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

import { createHash } from 'node:crypto';
import { EventEmitter } from 'node:events';
import { basename } from 'node:path';
import { Address, compileCharts, decodeTraces, Host, SimulatedClock, Spawner } from '@tinyactors/node';
import { Clock } from './clock.mjs';
import { Operator } from './operator.mjs';
import { kept } from './regressions.mjs';
import { Relay, RELAY_TYPE } from './relay.mjs';
import { acceptance, accepted } from './surface.mjs';
import { dependencies, explained, story } from './explain.mjs';
import { Trace } from './trace.mjs';
import { Subscriptions } from './subscriptions.mjs';
import { actionSchemas } from './action-schemas.mjs';
import { ChooserService } from './chooser-service.mjs';
import { CONDITIONS, monitorSubscriptions } from './world.mjs';

// The runtime charts Verify spawns itself when the runtime holds them.
const BOUNDARY = ['unanswered', 'answers', 'errors'];
// What the host counts per chart, as the errors monitor's observations.
const ERRORS = [['errorsExecution', 'error.execution'], ['errorsPlatform', 'error.platform'], ['faults', 'fault']];
const FOREVER = '3153600000s'; // a century: an episode a person runs has no budget
const WORLD = '(world)'; // the world host's key; an application host's is its system

// An actor's configuration from the host's state value ("s", { p: "c" }, ...).
function configurationOf(value) {
  if (typeof value === 'string') return [value];
  if (!value || typeof value !== 'object') return [];
  return Object.entries(value).flatMap(([state, inner]) => [state, ...configurationOf(inner)]);
}

const HISTORY = 50_000; // steps kept for a finding's path

// Simulated milliseconds as a person reads a duration: 900 ms, 2.5 s, 2 min 50 s.
export function duration(ms) {
  if (ms < 1000) return `${ms} ms`;
  if (ms < 60_000) return `${+(ms / 1000).toFixed(1)} s`;
  const minutes = Math.floor(ms / 60_000); const seconds = Math.round((ms % 60_000) / 1000);
  return seconds ? `${minutes} min ${seconds} s` : `${minutes} min`;
}

// The image of an empty slot: one chart of a name nothing else has.
const fillers = [];
function filler(slot) {
  if (!fillers[slot]) {
    const compiled = compileCharts([{ name: `slot-${slot}.scxml`, text: `<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="verify.slot.${slot}"><final id="empty"/></scxml>` }]);
    fillers[slot] = compiled.image;
    compiled.close();
  }
  return fillers[slot];
}

// The commands that change a run beside the chooser's answers (a person's
// answers are the chooser's own; who holds a driver changes who answers,
// not what): each is an input of the run's journal.
export const INPUTS = new Set(['link.condition', 'link.once', 'processor.send', 'driver.send']);

// A host that does not go idle: a chart that answers its own errors
// inside one macrostep, or actors that hand an event back and forth with
// no delay. The core bounds no run, so idle() would never come. A settle
// still waiting after `poll` ms reads the host's counters, and stops once
// a chart turned more than `macrosteps` macrosteps, raised more than
// `errors` errors or burned more than `fuel` fuel since. Obsidian's busiest
// settle, in eight hour-long episodes: 80 macrosteps of one chart, 44
// errors (the links telling an episode that had ended), 2,383 fuel.
export const RUNAWAY = { poll: 100, macrosteps: 10_000, errors: 1_000, fuel: 1_000_000 };

// The run stopped by RUNAWAY: `detail` {host, chart, actors, event,
// transitions, macrosteps, errors, fuel, message}.
export class Runaway extends Error {
  constructor(detail) { super(detail.message); this.detail = detail; }
}

// A runaway as `verify fuzz` reports it (with the episode's `seed`) and
// `verify server` streams it.
export function harnessText(detail) {
  return `harness finding: ${detail.message}\n  found ${detail.seed === undefined ? '' : `by seed ${detail.seed} `}at ${detail.at} ms; that episode stopped there. A world processor's catch-all that answers its own errors, or actors that answer each other at once, keep a host from going idle (tinyactors-verify/AGENTS.md).`;
}

const counters = (stats) => Object.fromEntries(stats.charts.map((c) => [c.name, {
  macrosteps: c.macrosteps, fuel: c.fuel, execution: c.errorsExecution, communication: c.errorsCommunication,
  errors: c.errorsExecution + c.errorsCommunication + c.errorsPlatform,
}]));

export class Simulation extends EventEmitter {
  // world: loadWorld's; seed: the chooser's and the trace IDs' (default
  // the world's); fuzz: the episode changes the links' weather and stops at
  // its first finding, else a person sets conditions and it never stops;
  // journal: the chooser's answers to replay ([{ question, value }]), past
  // whose end it answers each question's first option.
  // data: read each actor's data after every settle and stream `data` (a person watching; fuzz has no use for it).
  // `watch`: Verify's runtime and the world's monitors only, for a live
  // system's trace (src/watch.mjs): no application, processor, link or driver.
  // `drive`: a Drive (src/drive.mjs): the world's driven links' requests
  // also go to the live system, whose answers the requesters hear, and the
  // shadow's answers are predictions the `shadow` monitor holds them to.
  constructor(world, { seed = world.seed, fuzz = null, journal = null, rest = null, data = false, watch = false, drive = null, log = () => {} } = {}) {
    super();
    this.watch = watch;
    this.drive = drive;
    this.world = world;
    this.subscriptions = new Subscriptions(this);
    this.seed = seed;
    this.chooserJournal = journal;
    this.rest = rest; // the chooser past a journal's answers: 'first' (default) or 'sample'
    this.fuzz = fuzz;
    this.log = log;
    this.closed = false;
    this.stopped = null;   // a Runaway's detail: the episode stopped there
    this.journal = [];
    this.actors = new Map(); // id → { id, name, chart, group, parent, host, configuration }
    this.known = new Map();  // id → every actor ever seen, for a restore that brings one back
    this.names = new Map();  // `${system} ${name}` → id
    this.parts = new Map();  // session id → part, for the actors Verify spawned
    this.spawnedNames = new Map(); // session id → name, known at once (the trace's come a turn later)
    this.children = new Map(); // session id → the actor that asked for it (builtin `children`)
    this.hosts = new Map();  // key → { key, system, host, applications, generation, snapshot, images }
    this.operations = [];    // the operator's actions done, as the stream's `operator` events
    this.links = new Map(world.links.map((link) => [link.id, { ...link, actorID: null }]));
    // a driven link's weather is the live network's, not Verify's
    for (const link of this.links.values()) if (drive?.drives(link.id)) Object.assign(link, { condition: 'up', conditions: ['up'] });
    this.errorCounts = new Map();
    this.history = []; // every step so far (the last HISTORY), for a finding's path
    this.observations = []; // what the episode took, for a finding's explanation (the last HISTORY)
    this.found = [];   // this run's findings, for a UI that connects (or rewinds) after them
    this.data = data;
    this.values = new Map();   // actor id → { text, variables }: its data as last streamed
    this.touched = new Map();  // actor id → its last step since the data was read
    this.assigned = new Map(); // step id → { variable: { before, after } } it changed (the last HISTORY)
    this.pendingFindings = []; // findings of the settle under way, emitted after its data is read
    this.taken = new Set();    // the driver actors a person holds (`driver.take`)
    this.inputs = [];          // a person's commands as journal entries (`record`)
    this.stepCount = 0;        // the steps taken so far (as a replay takes them), where an input happened
    this.streamedSteps = 0;    // every step streamed, for a turn's `turn` event
    this.questions = new Map(); // id → a person's open question, the stream's `choice`
    this.told = [];            // what the chooser sent the person this settle, streamed at its end
    this.requests = [];
    this.clock = new SimulatedClock();
    this.time = new Clock(this);
    // `live`: watch mode's hooks (src/watch.mjs), for the live host's spans
    // read by this same trace, so a cause crosses from a live step to the
    // observer's and on to a monitor's
    this.live = null;
    this.trace = new Trace({
      actorOf: (target) => this.live?.actorOf(target) ?? this.actorOf(target),
      timeOf: (span) => (span.host === 'live' ? this.live?.timeOf(span) : undefined),
      on: {
        actor: (actor) => (actor.host === 'live' ? this.live.onActor(actor) : this.onActor(actor)),
        step: (step) => (this.live?.isLive(step.actor) ? this.live.onStep(step) : this.onStep(step)),
        ended: (ended) => this.onEnded(ended),
      },
    });
    this.decisions = new ChooserService();
    this.operator = new Operator();
    // the person at the end of the chooser's `person` sends: what it asks
    // goes to the stream once the settle's steps have (src/simulation.mjs, settle)
    this.person = { receive: (send) => { this.told.push({ event: send.event, data: send.data ?? {} }); } };
    this.relay = new Relay({
      route: (from, type, sender) => this.route(from, type, sender),
      partOf: (session) => this.parts.get(String(session)) ?? this.actors.get(String(session))?.group,
      nameOf: (session) => this.spawnedNames.get(String(session)) ?? this.actors.get(String(session))?.name,
      relayed: (traceparent, record) => {
        if (!this.subscriptions.outgoing.has(record.event)) delete record.data;
        this.trace.relayed(this.trace.idOf(traceparent), record);
      },
      failed: (sent, sender, link) => this.trace.failed(this.trace.idOf(sent), sender, this.trace.idOf(link)),
      notice: (text) => this.log(text),
      driven: (link) => !!this.drive?.drives(link),
      perform: (link, event, data) => this.drive.perform(link, event, data),
      observe: (data, traceparent) => this.host.send(BigInt(this.episode), 'observation', data, traceparent ? { traceparent } : undefined),
      deliver: (fn) => this.exclusive(async () => { if (this.closed) return; fn(); await this.settle(); }).catch((error) => this.log(`drive: ${error.stack ?? error}`)),
    });
  }

  // A started simulation, settled: every part spawned, no input yet.
  static async start(world, options) {
    const simulation = new Simulation(world, options);
    await simulation.boot();
    return simulation;
  }

  // The address of a world actor (in the world host's system), or of an
  // application's actor when `system` is the application's.
  address(name, system = this.system) {
    return Address.fromName(system, name).text;
  }

  // The world host's system.
  get system() {
    return this.world.system;
  }

  // The world host (Verify's runtime and the world's charts).
  get host() {
    return this.hosts.get(WORLD)?.host;
  }

  hostOf(id) {
    return this.hosts.get(this.actors.get(String(id))?.host ?? WORLD)?.host;
  }

  // An event for any actor, in whichever host it lives.
  send(id, event, data) {
    this.hostOf(id).send(BigInt(id), event, data);
  }

  // The time until the first host's next deadline, or undefined.
  get nextDeadline() {
    const due = [...this.hosts.values()].flatMap((entry) => [entry.host.nextDeadline, entry.snapshotAt === null ? undefined : Math.max(0, entry.snapshotAt - this.clock.now)])
      .filter((d) => d !== undefined);
    return due.length ? Math.min(...due) : undefined;
  }

  // The trace IDs' seed of a host: the world's is the run's seed, each
  // application host's (and each restart's) its own, so span ids never repeat.
  traceSeed(entry) {
    return (this.seed + entry.index * 1_000_003 + entry.generation * 7_919_993) % 2 ** 32;
  }

  options(entry) {
    const { generation } = entry; // this host's: a restart's host is the next
    const ioProcessors = Object.fromEntries([RELAY_TYPE, ...this.world.links.map((link) => link.type)].map((type) => [type, this.relay]));
    if (entry.key === WORLD) {
      const report = (send,event,data) => this.host.send(BigInt(this.episode),event,data,{traceparent:send.traceparent});
      ioProcessors.publish = { receive: send => {
        const id = String(send.session);
        const source = this.parts.get(id) ?? this.actors.get(id)?.group;
        const {_targets, ...fields} = send.data ?? {};
        report(send, 'observation', {...fields, source, kind:send.event});
      }};
      ioProcessors.verify = { receive: send => {
        if (send.event === 'finding') report(send, 'finding', send.data);
        else if (send.event === 'deliver') this.decisions.receive(send);
        else this.person.receive(send);
      }};
      ioProcessors.inspect = { receive: send => {
        this.subscriptions.reads.push(send);
        return Promise.resolve();
      }};
    }
    for (const builtin of this.world.builtins) ioProcessors[builtin.type] = this.builtin(builtin.processor);
    return {
      system: entry.system,
      clock: this.clock,
      // every datamodel an application may declare; the "node" charts' modules
      // are those its applications name (<application modules>)
      datamodels: { ecmascript: {}, node: {} },
      modules: Object.assign({}, ...entry.applications.map((application) => application.moduleSet ?? {})),
      ioProcessors,
      services: { 'verify:chooser': invocation => this.choose(invocation) },
      config: { system: { ticksPerSecond: 1000, traceSeed: this.traceSeed(entry) }, telemetry: { values: true, valueLimit: 65536, renderBytes: 262144 } },
      telemetry: (signal, data) => { if (signal === 'traces') this.requests.push({ key: entry.key, generation: `${entry.key}#${generation}`, data }); },
      transport: (send) => this.transport(send),
      log: (line) => this.log(`[${line.session}${line.label ? ` ${line.label}` : ''}] ${line.text}`),
      onHandlerError: (error) => this.log(`a handler failed: ${error?.stack ?? error}`),
      onError: (actor, error) => this.log(`actor ${actor.id} faulted: ${error.message}`),
      onDone: (actor, data) => this.onDone(actor, data),
    };
  }

  // A send to another system: the actor of that name or session in the
  // host of that system, its trace context kept.
  transport(send) {
    const target = send.message.target;
    const to = [...this.hosts.values()].find((entry) => entry.system === target.system);
    if (!to) { send.fail(); return; }
    const local = target.name !== undefined ? Address.fromName(to.system, target.name).text : Address.fromSession(to.system, target.session).text;
    try { to.host.send({ ...send.message, target: local }); } catch { send.fail(); }
  }

  // A host for `entry`: new from the images, or restored from a snapshot.
  async open(entry, snapshot = null) {
    entry.host = snapshot ? Host.restore(snapshot, entry.images, this.options(entry)) : new Host(entry.images, this.options(entry));
    await entry.host.traceConfigure({ detail: 'full', values: true });
  }

  choose(invocation) {
    const {question, options} = invocation.data ?? {};
    const actor = invocation.host.actor(invocation.session);
    const label = question ?? (this.spawnedNames.get(String(invocation.session)) ?? actor.address.text) + ' ' + invocation.invokeid;
    if (options !== undefined) return this.decisions.start(invocation, options, label);
    // A bare invocation offers active transitions. A driver with generated
    // data or state-dependent eligibility supplies explicit options instead.
    const group = this.parts.get(String(invocation.session));
    const driver = [...this.world.drivers,...this.world.processors].find(d => d.name === group);
    if (!driver) throw new Error('A bare verify:chooser needs a driver or fake');
    return actor.state().then(({value}) => {
      if (!invocation.running) return;
      const events = accepted(this.world.acceptance[driver.chart], configurationOf(value));
      const candidates = actionSchemas(this.world).candidates(driver.chart, events);
      return this.decisions.start(invocation, candidates, label);
    });
  }

  async boot() {
    const { world } = this;
    const hosted = (key, system, applications) => ({ key, system, applications, index: this.hosts.size, generation: 0, snapshot: null, snapshotAt: null, images: [] });
    this.hosts.set(WORLD, hosted(WORLD, this.system, []));
    for (const application of this.watch ? [] : world.applications) {
      const key = application.system === this.system ? WORLD : application.system;
      const entry = this.hosts.get(key) ?? hosted(key, application.system, []);
      entry.applications.push(application);
      this.hosts.set(key, entry);
    }
    // Every image has a slot, its segment in whichever host loads it, so a
    // session's id (which carries its segment) names one actor in the
    // whole world: the applications', then Verify's runtime and the
    // world's charts, then each application's next version. A host loads
    // its own images and an empty filler in every other slot below them:
    // a segment whose every chart a later one replaces is retired at the
    // host's first turn, so a host holding a second application of the
    // same charts (a plugin per device) could spawn only the later one's.
    this.slots = [...world.applications.map((a) => a.image), world.runtimeImage, world.worldImage, ...world.applications.map((a) => a.nextImage)];
    for (const entry of this.hosts.values()) {
      const own = new Set(entry.applications.map((a) => a.image));
      if (entry.key === WORLD) for (const image of [world.runtimeImage, world.worldImage]) if (image) own.add(image);
      const last = Math.max(...[...own].map((image) => this.slots.indexOf(image)));
      entry.images = this.slots.slice(0, last + 1).map((image, slot) => (own.has(image) ? image : filler(slot)));
    }
    for (const entry of this.hosts.values()) {
      // an application host snapshots this long after each change, as
      // tinyactors-support's host does (`<application snapshots>`)
      const delays = entry.key === WORLD ? [] : entry.applications.map((a) => a.snapshots).filter((d) => d !== null && d !== undefined);
      entry.snapshotDelay = delays.length ? Math.min(...delays) : null;
      // and every this long whatever changed (`<application snapshotsEvery>`)
      const periods = entry.key === WORLD ? [] : entry.applications.map((a) => a.snapshotsEvery).filter((d) => d !== null && d !== undefined);
      entry.snapshotEvery = periods.length ? Math.min(...periods) : null;
      entry.snapshotAt = entry.snapshotEvery;
      await this.open(entry);
    }
    world.acceptance ??= world.worldImage ? await acceptance(world.worldImage) : {};

    const runtime = (chart) => world.charts[chart]?.group === 'verify';
    const spawn = (chart, name, part, params) => this.spawn(chart, name, part, params);
    const common = { chooser: this.address('chooser'), episode: this.address('episode') };
    const boundary = [...BOUNDARY, ...(this.drive ? ['shadow'] : [])].filter(runtime);
    const monitors = monitorSubscriptions(world, boundary);
    if (runtime('chooser')) {
      const journal = this.chooserJournal && this.chooserJournal.map(({ question, value }) => ({ question, value }));
      spawn('chooser', 'chooser', 'verify', { seed: this.seed, ...(journal ? { journal } : {}), ...(this.rest ? { rest: this.rest } : {}) });
    }
    if (runtime('episode')) {
      this.episode = String(spawn('episode', 'episode', 'verify', {
        chooser: common.chooser,
        monitors: monitors.map(({name, subscriptions}) => ({name, address:this.address(name), subscriptions})),
        links: (this.watch ? [] : [...this.links.values()]).map((link) => ({ name: link.id, address: this.address(`link:${link.id}`), conditions: this.fuzz ? link.conditions : [] })),
        budget: this.fuzz ? `${Math.ceil(this.fuzz.horizon / 1000)}s` : FOREVER,
        stopAtFirst: false,   // fuzz decides which finding ends a run (src/episode.mjs)
        // how often the links' weather changes, and up's weight against each fault's (default the chart's)
        ...(this.fuzz?.weather ? { weather: `${Math.ceil(this.fuzz.weather / 1000)}s` } : {}),
        ...(this.fuzz?.calm ? { calm: this.fuzz.calm } : {}),
      }).id);
    }
    const may = Object.fromEntries(world.processors.filter((p) => Object.keys(p.answers).length).map((p) => [p.type, p.answers]));
    for (const name of boundary) spawn(name, name, 'verify', { ...common, ...(name === 'answers' ? { may } : {}) });
    if (!this.watch) for (const processor of world.processors) spawn(processor.chart, processor.name, processor.name, { ...common, ...processor.params, ...this.drive?.seeded[processor.name] });
    for (const link of this.watch ? [] : this.links.values()) {
      const application = world.applications.find((a) => a.name === link.to);
      const far = this.address(link.actor ?? link.to, application?.system);
      link.actorID = String(spawn(link.chart, `link:${link.id}`, link.id, { ...common, ...link.params, name: link.id, far, condition: link.condition, notifications: link.notifications }).id);
    }
    for (const driver of this.watch ? [] : world.drivers) {
      for (let i = 1; i <= driver.count; i++) spawn(driver.chart, driver.count > 1 ? `${driver.name}.${i}` : driver.name, driver.name, { ...common, ...driver.params });
    }
    for (const monitor of world.monitors) spawn(monitor.chart, monitor.name, monitor.name, { ...common, ...monitor.params });
    // watch mode's observers: a live system's steps as observations (src/watch.mjs)
    if (this.watch) for (const observer of world.observers) spawn(observer.chart, observer.name, observer.name, { ...common, ...observer.params });
    for (const entry of this.hosts.values()) await this.startApplications(entry);
    await this.settle();
  }

  // An application host's actors as the world file says: its `<actor>`s,
  // else the image's boot actors. `rebuilt`: started again from its images,
  // each actor's params with what it `reads` from the world processors now.
  async startApplications(entry, { rebuilt = false } = {}) {
    for (const application of entry.applications) {
      if (!application.actors.length) { entry.host.boot(entry.images.indexOf(application.image)); continue; }
      for (const actor of application.actors) this.spawn(actor.chart, actor.name, application.name, rebuilt ? await this.paramsOf(actor) : actor.params, entry);
    }
  }

  // An application actor's params as its code would compute them at
  // start: the world file's, and for each param it `reads`
  // ({ param: "processor variable" }), that world processor's variable now
  // (the Obsidian plugin's login reads whether the device holds tokens).
  async paramsOf(actor) {
    const params = { ...actor.params };
    for (const [param, from] of Object.entries(actor.reads ?? {})) {
      const [processor, variable] = String(from).split(/\s+/);
      const session = [...this.spawnedNames].find(([, name]) => name === processor)?.[0];
      if (!session) throw new Error(`<actor name="${actor.name}" reads> names ${processor}, which is no world processor`);
      const { variables } = await this.host.actorContext({ session: BigInt(session) });
      params[param] = variables[variable];
    }
    return params;
  }

  // The link actor of a send of `type` from the actor `sender` of part
  // `from`: a link from that actor's name first, then from a prefix of it
  // (`phone.*`), then from its part, then from any part.
  route(from, type, sender) {
    const links = [...this.links.values()].filter((link) => link.type === type);
    const named = (l) => sender && (l.from === sender || (l.from?.endsWith('*') && sender.startsWith(l.from.slice(0, -1))));
    const link = links.find((l) => l.from === sender && sender) ?? links.find(named) ?? links.find((l) => l.from === from) ?? links.find((l) => l.from === null);
    return link && { actor: BigInt(link.actorID), host: this.host, id: link.id };
  }

  // An actor Verify spawns in `entry`'s host (the world host's by default),
  // its part and name known before its first send.
  spawn(chart, name, part, params, entry = this.hosts.get(WORLD)) {
    const actor = entry.host.spawn(chart, { name, params });
    this.parts.set(String(actor.id), part);
    if (name) this.spawnedNames.set(String(actor.id), name);
    return actor;
  }

  // The processors a builtin names: the package's Spawner; `children`, a
  // spawner whose spawner hears `actor.done` {name, address, data} when
  // the child reaches a final state (an application's chart in its
  // application's host); `operator`, the host's operations on an
  // application (src/operator.mjs).
  builtin(kind) {
    if (kind === 'spawner') return new Spawner();
    if (kind === 'operator') return this.operator;
    if (kind === 'children') {
      return { receive: (send) => {
        const { chart, name, params, application } = send.data ?? {};
        let actor;
        let entry;
        try {
          // the application the spawn names, else an application actor's
          // child is its application's, in its host (two devices may run
          // one application's charts); a world chart's child is the world's
          const parent = this.actors.get(String(send.session));
          const parentPart = this.parts.get(String(send.session)) ?? parent?.group;
          const group = this.world.charts[chart]?.group;
          const ofApplication = (name) => this.world.applications.some((a) => a.name === name);
          const part = ofApplication(application) ? application : ofApplication(parentPart) ? parentPart : ofApplication(group) ? group : (parentPart ?? group);
          entry = this.hostOfApplication(part) ?? this.hosts.get(WORLD);
          actor = this.spawn(chart, name, part, params, entry);
        } catch { send.fail(); return; }
        this.children.set(String(actor.id), send.session);
        send.answer('spawned', { name, address: Address.fromSession(entry.system, actor.id).text });
      } };
    }
    throw new Error(`no builtin processor ${kind}`);
  }

  hostOfApplication(name) {
    return [...this.hosts.values()].find((entry) => entry.applications.some((a) => a.name === name));
  }

  onDone(actor, data) {
    const parent = this.children.get(String(actor.id));
    if (parent === undefined) return;
    this.children.delete(String(actor.id));
    const name = this.spawnedNames.get(String(actor.id));
    const system = this.hosts.get(this.actors.get(String(actor.id))?.host ?? WORLD)?.system ?? this.system;
    try {
      this.hostOf(parent).send(parent, 'actor.done', { name: name ?? null, address: Address.fromSession(system, actor.id).text, data: data ?? null });
    } catch { /* the spawner ended */ }
  }

  // The actor a send's target text names in one of the hosts, or undefined.
  actorOf(target) {
    const text = String(target);
    if (text.startsWith('#_scxml_')) return text.slice(8);
    if (!text.startsWith('tinyactors://')) return undefined;
    const parsed = new Address(text);
    if (![...this.hosts.values()].some((entry) => entry.system === parsed.system)) return undefined;
    if (parsed.session !== undefined) return String(parsed.session);
    return parsed.name !== undefined ? this.names.get(`${parsed.system} ${parsed.name}`) : undefined;
  }

  // An actor's id by its name, in the world host or in `system`.
  idOf(name, system = this.system) {
    return this.names.get(`${system} ${name}`);
  }

  groupOf(actor) {
    const applications = this.hosts.get(actor.host)?.applications ?? [];
    if (actor.host?.startsWith('live:')) {
      const system = actor.host.slice(5);
      const app = this.world.applications.find(a => a.system === system && a.charts.includes(actor.chart));
      if (app) return app.name;
    }
    return this.parts.get(actor.id)
      ?? (actor.parent && this.actors.get(actor.parent)?.group)
      ?? (applications.length === 1 ? applications[0].name : undefined)
      ?? this.world.charts[actor.chart]?.group;
  }

  onActor({ id, name, chart, parent, host = WORLD, at, configuration }) {
    const actor = { id, chart, parent, host, configuration: configuration ?? [] };
    const system = this.hosts.get(host)?.system;
    if (name) { actor.name = name; this.names.set(`${system} ${name}`, id); }
    actor.group = this.groupOf(actor);
    this.actors.set(id, actor);
    this.known.set(id, actor);
    this.subscriptions.lifecycle(actor, 'spawned');
    const event = { type: 'actor', id, chart, group: actor.group, at };
    if (name) event.name = name;
    if (parent) event.parent = parent;
    if (configuration) event.configuration = configuration;
    this.emit('event', event);
  }

  onStep(step) {
    this.streamedSteps++;
    // the chooser's steps that hand questions to a person and back are who
    // answers, not what happens: a replay from the journal has none
    if (!(step.chart === 'chooser' && ['take', 'release', 'choice.answer'].includes(step.event?.name))) this.stepCount++;
    const actor = this.actors.get(step.actor);
    if (actor) actor.configuration = step.configuration;
    this.subscriptions.step(actor, step);
    if (this.data) this.touched.set(step.actor, step.id);
    this.history.push(step);
    if (this.history.length > HISTORY) this.history.splice(0, this.history.length - HISTORY);
    this.emit('event', step);
    if (step.actor === this.episode) this.fromEpisode(step);
  }

  // What the episode took: an observation (a link's condition is the
  // stream's `link`) or a finding, caused by the step that sent it.
  fromEpisode(step) {
    const name = step.event?.name;
    if (name !== 'observation' && name !== 'finding') return;
    const { kind, key, promise, message, source, _targets, ...rest } = step.event.data ?? {};
    const from = step.cause && this.trace.actorOfStep.get(step.cause);
    const base = { at: step.at, ...(source ? {source} : {}), ...(from ? { actor: from } : {}), ...(step.cause ? { cause: step.cause } : {}) };
    if (name === 'finding') {
      // with data, emitted once the settle has read it, so each step of its explanation carries what it assigned;
      // fuzz reads none, and its run ends at the finding's step
      const emit = () => this.emitFinding(step, base, { promise, key, message });
      if (this.data) this.pendingFindings.push(emit); else emit();
      return;
    }
    this.observations.push({ kind, key, ...(source ? {source} : {}), cause: step.cause, at: step.at, ...(from ? { actor: from } : {}), data: rest });
    if (this.observations.length > HISTORY) this.observations.splice(0, this.observations.length - HISTORY);
    const link = kind === 'condition' && this.links.get(rest.link);
    if (link) {
      link.condition = rest.condition;
      this.emit('event', { type: 'link', id: link.id, condition: rest.condition, at: step.at, ...(step.cause ? { cause: step.cause } : {}) });
      return;
    }
    this.emit('event', { type: 'observation', ...base, kind, key, data: rest });
  }

  // A finding: the steps it depends on, and the ones `verify fuzz` explains it with, each with the values it assigned.
  emitFinding(step, base, { promise, key, message }) {
    const kinds = new Map([...this.world.applications.map((a) => [a.name, 'application']), ...this.world.processors.map((p) => [p.name, 'processor']),
      ...this.world.drivers.map((d) => [d.name, 'driver']), ...this.world.monitors.map((m) => [m.name, 'monitor'])]);
    const run = { storySpec:this.world.presentation?.story, steps: this.history, actors: this.known, observations: this.observations, finding: { cause: step.cause, actor: base.actor, key }, kinds, changed: this.assigned };
    const path = dependencies(run, step.cause).map((s) => s.id);
    const { earlier, steps } = explained(run);
    const explanation = steps.map(({ step: s, text }) => {
      const entry = { step: s.id, at: s.at, actor: s.actor, text };
      if (s.event?.name) entry.event = s.event.name;
      if (s.cause) { entry.cause = s.cause; const from = this.trace.actorOfStep.get(s.cause); if (from) entry.from = from; }
      if (this.assigned.has(s.id)) entry.assigned = Object.fromEntries(Object.entries(this.assigned.get(s.id)).map(([k, v]) => [k, v.after]));
      return entry;
    });
    const finding = { type: 'finding', ...base, promise, key, message, path, explanation, ...(earlier ? { earlier } : {}), story: story(run) };
    this.found.push(finding);
    this.emit('event', finding);
  }

  onEnded({ id, at }) {
    const actor = this.actors.get(id);
    const key = actor?.name && `${this.hosts.get(actor.host)?.system} ${actor.name}`;
    if (key && this.names.get(key) === id) this.names.delete(key);
    if (actor) this.subscriptions.lifecycle(actor, 'ended');
    if (actor) actor.ended = at;
    this.actors.delete(id);
    this.values.delete(id); this.touched.delete(id);
    this.emit('event', { type: 'ended', id, at });
  }

  // Every host turned until none has anything to do, and their traces
  // read together (a send between hosts is one cause). A round that read
  // no span left every host idle. Then the operator's asks are done, and
  // the hosts' error counters go to the episode as `error` observations
  // (the errors monitor's): both are more work, so turn again.
  async settle() {
    if (this.stopped) throw new Runaway(this.stopped);
    for (let round = 0; round < 1000; round++) {
      for (const entry of this.hosts.values()) {
        await this.idle(entry);
        await entry.host.traceEnd();
        await this.idle(entry);
      }
      const spans = this.requests.splice(0).flatMap(({ key, generation, data }) => decodeTraces(data).map((span) => ({ ...span, host: key, generation })));
      if (spans.length) this.trace.ingest(spans, this.clock.now);
      else this.trace.flush(this.clock.now, (span) => span.host !== 'live'); // a live step waits for watch mode's own flush
      // a host that changed snapshots its delay later (`<application snapshots>`)
      for (const key of new Set(spans.map((span) => span.host))) {
        const entry = this.hosts.get(key);
        if (entry && entry.snapshotDelay !== null) entry.snapshotAt = Math.min(entry.snapshotAt ?? Infinity, this.clock.now + entry.snapshotDelay);
      }
      let more = spans.length > 0;
      if (await this.subscriptions.flush()) more = true;
      if (!more) for (const send of this.operator.take()) { await this.operate(send); more = true; }
      if (await this.observeErrors()) more = true;
      if (!more) {
        await this.readData();
        for (const emit of this.pendingFindings.splice(0)) emit();
        this.tellPerson();
        return;
      }
    }
    throw new Error('the world did not settle in 1000 rounds');
  }

  // The host's idle(), bounded (RUNAWAY): throws Runaway naming the chart
  // that kept the host from going idle.
  async idle(entry) {
    let settled = false, failure = null;
    const idle = entry.host.idle().then(() => { settled = true; }, (error) => { settled = true; failure = error; });
    let base = null, baseAt = 0;
    while (!settled) {
      await Promise.race([idle, new Promise((resolve) => setTimeout(resolve, RUNAWAY.poll))]);
      if (settled) break;
      const now = counters(await entry.host.hostStats());
      if (settled) break;
      if (!base) { base = now; baseAt = Date.now(); continue; }
      const over = Object.entries(now).map(([chart, c]) => {
        const b = base[chart] ?? { macrosteps: 0, fuel: 0, errors: 0, execution: 0, communication: 0 };
        return { chart, macrosteps: c.macrosteps - b.macrosteps, errors: c.errors - b.errors, fuel: c.fuel - b.fuel,
                 execution: c.execution - b.execution, communication: c.communication - b.communication };
      }).filter((d) => d.macrosteps > RUNAWAY.macrosteps || d.errors > RUNAWAY.errors || d.fuel > RUNAWAY.fuel)
        .sort((a, b) => b.fuel - a.fuel);
      if (over.length) {
        // the episode stops here: the clock pauses, the stream says why
        // (`harness`), and every later turn is refused until a rewind
        this.stopped = await this.runaway(entry, { ...over[0], ms: Date.now() - baseAt });
        this.time.running = false;
        this.emit('event', { type: 'harness', ...this.stopped, text: harnessText(this.stopped) });
        this.emitClock();
        throw new Runaway(this.stopped);
      }
    }
    if (failure) throw failure;
  }

  // What kept a host from going idle: the chart, its actors, the event and
  // the transitions it repeats. Actors handing an event back and forth
  // finish their macrosteps, so the trace names the event and transition;
  // a macrostep that never ends leaves no span, so its event is the error
  // its counters raise and its transitions those of the chart that take it.
  async runaway(entry, over) {
    const host = entry.host;
    const actors = [];
    for (let page = await host.actorList({ limit: 512 }); ; page = await host.actorList({ limit: 512, cursor: page.cursor })) {
      for (const session of page.sessions) {
        const actor = await host.actorGet({ session: BigInt(session) });
        if (actor.chart === over.chart) actors.push(this.actors.get(String(session))?.name ?? this.spawnedNames.get(String(session)) ?? String(session));
      }
      if (page.cursor === null) break;
    }
    let event = null, transitions = [];
    if (over.macrosteps > RUNAWAY.macrosteps) {
      await host.traceEnd();
      await new Promise((resolve) => setImmediate(resolve));
      const spans = this.requests.filter((r) => r.key === entry.key).slice(-4).flatMap((r) => decodeTraces(r.data))
        .filter((span) => span.attributes['tinyactors.chart.name'] === over.chart && span.attributes['tinyactors.span.kind'] === 'microstep');
      event = spans.map((span) => span.attributes['scxml.event.name']).filter(Boolean).at(-1) ?? null;
      transitions = [...new Set(spans.slice(-8).flatMap((span) => span.attributes['scxml.transition'] ?? []))];
    } else {
      event = over.execution >= over.communication ? 'error.execution' : 'error.communication';
      let chart = this.world.acceptance?.[over.chart];
      for (const image of chart ? [] : entry.images) chart ??= (await acceptance(image).catch(() => ({})))[over.chart];
      transitions = (chart?.transitions ?? []).filter((t) => t.events.some((e) => e === '*' || event === e || event.startsWith(e.replace(/\.?\*?$/, '.'))))
        .map((t) => `${t.source} on ${t.events.join(' ')}`);
    }
    const counts = `${over.macrosteps} macrosteps, ${over.errors} errors and ${over.fuel} fuel in ${over.ms} ms of wall time`;
    const message = `the ${entry.key} host did not go idle: ${over.chart} (${actors.join(', ') || 'no live actor'}) ` +
      `${event ? `takes ${event}` : 'runs'}${transitions.length ? ` by ${transitions.join(', ')}` : ''}, again and again: ${counts}`;
    return { host: entry.key, chart: over.chart, actors, event, transitions, macrosteps: over.macrosteps, errors: over.errors, fuel: over.fuel, at: this.clock.now, message };
  }

  // The chooser's questions for a person and their answers, as the
  // stream's `choice` and `chosen`. A new question pauses the running
  // clock: time goes on past it only when the person runs it on.
  tellPerson() {
    let asked = false;
    for (const { event, data } of this.told.splice(0)) {
      if (event === 'choice') {
        const actor = /#_scxml_(\d+)$/.exec(data.asker ?? '')?.[1] ?? null;
        const choice = { type: 'choice', id: data.id, actor, question: data.question, options: data.options, at: this.clock.now };
        this.questions.set(data.id, choice);
        this.emit('event', choice);
        asked = true;
      } else if (event === 'chosen' || event === 'withdrawn') {
        this.questions.delete(data.id);
        this.emit('event', { type: 'chosen', id: data.id, value: data.value, at: this.clock.now });
      }
    }
    if (asked && this.time.running) this.time.pause();
  }

  // The data of each actor a step touched since the last read, streamed as
  // `data` when it changed: the step that changed it (the actor's last of
  // the settle), the whole value and the names of the variables that changed.
  async readData() {
    if (!this.data || !this.touched.size) return;
    const touched = [...this.touched]; this.touched.clear();
    for (const [id, step] of touched) {
      const entry = this.hosts.get(this.actors.get(id)?.host);
      if (!entry?.host) continue;
      let variables;
      try { ({ variables } = await entry.host.actorContext({ session: BigInt(id) })); } catch { continue; }
      const text = JSON.stringify(variables);
      const before = this.values.get(id);
      if (before?.text === text) continue;
      const changed = Object.keys(variables).filter((k) => JSON.stringify(variables[k]) !== JSON.stringify(before?.variables[k]));
      this.values.set(id, { text, variables });
      if (before) {
        this.assigned.set(step, Object.fromEntries(changed.map((k) => [k, { before: before.variables[k], after: variables[k] }])));
        if (this.assigned.size > HISTORY) this.assigned.delete(this.assigned.keys().next().value);
      }
      this.emit('event', { type: 'data', actor: id, step, at: this.clock.now, variables, changed });
    }
  }

  async observeErrors() {
    if (!this.episode || this.closed) return false;
    let observed = false;
    for (const entry of this.hosts.values()) {
      for (const chart of (await entry.host.hostStats()).charts) {
        for (const [field, event] of ERRORS) {
          // a restarted host counts from 0 again: its own counters
          const key = `${entry.key}#${entry.generation} ${chart.name} ${field}`;
          if (chart[field] <= (this.errorCounts.get(key) ?? 0)) continue;
          this.errorCounts.set(key, chart[field]);
          try {
            this.host.send(BigInt(this.episode), 'observation', { kind: 'error', key: chart.name, event, count: chart[field] });
            observed = true;
          } catch { /* the episode is over */ }
        }
      }
    }
    return observed;
  }

  // ---- the operator: what a person running an application does to its host ----

  // One ask of the operator processor, answered to the driver that sent it.
  async operate(send) {
    const action = send.event;
    const name = send.data?.application ?? this.world.applications[0]?.name;
    const entry = this.hostOfApplication(name);
    const answer = (event, data) => { try { send.answer(event, { action, application: name, ...data }); } catch { /* the driver ended */ } };
    if (!entry) { answer('operator.refused', { reason: `no application ${name}` }); return; }
    const cause = this.trace.stepOf(this.trace.idOf(send.traceparent));
    // An application of the world's system shares the world host: a
    // snapshot of it would hold the world too, so it only rebuilds.
    const shared = entry.key === WORLD;
    try {
      let detail;
      switch (action) {
        case 'snapshot':
          if (shared) throw new Error(`${name} shares the world's host (system ${entry.system}): give it a system of its own to snapshot it`);
          entry.snapshot = { bytes: entry.host.snapshot(), at: this.clock.now };
          detail = { at: this.clock.now };
          break;
        case 'restart': // graceful, as at SIGTERM: a snapshot now, restored at once
          if (shared) { detail = await this.rebuildShared(name); break; }
          entry.snapshot = { bytes: entry.host.snapshot(), at: this.clock.now };
          detail = await this.restart(entry, entry.snapshot);
          break;
        case 'crash': detail = shared ? await this.rebuildShared(name) : await this.restart(entry, entry.snapshot); break;
        case 'rebuild': detail = shared ? await this.rebuildShared(name) : await this.restart(entry, null); break;
        case 'deploy': detail = this.deploy(entry, { migrate: send.data?.migrate !== false }); break;
        default: throw new Error(`the operator does snapshot, restart, crash, rebuild and deploy, not ${action}`);
      }
      this.recordOperation(action, name, cause, detail);
      answer('operator.done', detail);
    } catch (error) {
      answer('operator.refused', { reason: error.message });
    }
  }

  recordOperation(action, application, cause, detail) {
    const event = { type: 'operator', action, application, at: this.clock.now, ...(cause ? { cause } : {}), ...detail };
    this.operations.push(event);
    this.subscriptions.lifecycle({group:application}, action, detail, cause);
    this.emit('event', event);
  }

  // The application host closed and opened again: from `snapshot` (its
  // actors as they were then, the world as it is now) or, with none, from
  // its images (a rebuild: the world file's actors, nothing remembered).
  // What its actors had asked through a link is forgotten: an answer that
  // comes later reaches nobody.
  async restart(entry, snapshot) {
    const before = [...this.actors.values()].filter((actor) => actor.host === entry.key);
    this.relay.forget(entry.host);
    entry.host.close();
    entry.generation++;
    entry.snapshotAt = entry.snapshotEvery === null ? null : this.clock.now + entry.snapshotEvery;
    for (const actor of before) this.onEnded({ id: actor.id, at: this.clock.now });
    await this.open(entry, snapshot?.bytes);
    if (!snapshot) {
      await this.startApplications(entry, { rebuilt: true });
      return { from: null };
    }
    const actors = [];
    for (let cursor; cursor !== null;) {
      const page = await entry.host.actorList(cursor === undefined ? {} : { cursor });
      for (const session of page.sessions) {
        const id = String(session);
        actors.push(id);
        const was = this.known.get(id) ?? {};
        const { value } = await entry.host.actorState({ session: BigInt(session) });
        const got = await entry.host.actorGet({ session: BigInt(session) });
        this.onActor({ id, name: was.name, chart: got.chart, parent: got.parent ? String(got.parent) : undefined, host: entry.key, at: this.clock.now, configuration: configurationOf(value) });
      }
      cursor = page.cursor;
    }
    // what the application's own code does after a restore (<application restored>)
    for (const application of entry.applications) {
      if (!application.restored) continue;
      try { entry.host.actor(application.restored).send('restored', {}); } catch { /* no such actor: nothing to tell */ }
    }
    return { from: snapshot.at, actors };
  }

  // An application in the world host starts again as a server's process
  // does: its actors end, and those the world file names start anew; what
  // the world processors kept stays.
  async rebuildShared(name) {
    const application = this.world.applications.find((a) => a.name === name);
    for (const [session, part] of [...this.parts]) {
      if (part !== application.name) continue;
      this.parts.delete(session);
      this.children.delete(session);
      try { this.host.terminate(BigInt(session)); } catch { /* ended already */ }
    }
    for (const actor of application.actors) this.spawn(actor.chart, actor.name, application.name, await this.paramsOf(actor));
    return { from: null };
  }

  // The application's next version (`<application next>`) added to its
  // host, and every running actor moved to it.
  deploy(entry, { migrate = true } = {}) {
    const next = entry.applications.filter((a) => a.nextImage && !entry.images.includes(a.nextImage));
    if (!next.length) throw new Error('no next version to deploy (<application next>)');
    for (const application of next) {
      for (let slot = entry.images.length; slot < this.slots.indexOf(application.nextImage); slot++) {
        entry.host.addImage(filler(slot));
        entry.images.push(filler(slot));
      }
      entry.host.addImage(application.nextImage);
      entry.images.push(application.nextImage);
    }
    if (migrate) entry.host.migrate({ wake: true });
    return { versions: next.map((a) => a.name), migrated: migrate };
  }

  // The snapshots due now (`<application snapshots>`), taken with every
  // host idle; one a migration refuses is tried again a delay later.
  snapshotDue() {
    for (const entry of this.hosts.values()) {
      if (entry.snapshotAt === null || entry.snapshotAt > this.clock.now) continue;
      try {
        entry.snapshot = { bytes: entry.host.snapshot(), at: this.clock.now };
        entry.snapshotAt = entry.snapshotEvery === null ? null : this.clock.now + entry.snapshotEvery;
      } catch {
        entry.snapshotAt = this.clock.now + (entry.snapshotDelay ?? entry.snapshotEvery);
      }
    }
  }

  emitClock() {
    this.emit('event', { type: 'clock', ...this.time.state() });
  }

  // Moves the clock `ms` forward, deadline by deadline, so that every run
  // takes the same steps and a replay is exact.
  async advance(ms) {
    let left = ms;
    while (left > 0 && !this.closed) {
      const due = this.nextDeadline;
      const step = due !== undefined && due > 0 && due < left ? due : left;
      this.clock.increment(step);
      left -= step;
      await this.settle();
      this.snapshotDue();
    }
    this.emitClock();
  }

  async advanceTo(at) {
    if (at > this.clock.now) await this.advance(at - this.clock.now);
  }

  // The chooser's answers so far, `made` [{ question, value }], and how
  // many of a replayed journal's it could not give (`diverged`).
  async choices() {
    const id = this.idOf('chooser');
    if (!id) return { made: [], diverged: 0 };
    const { variables } = await this.host.actorContext({ session: BigInt(id) });
    return { made: variables.made ?? [], diverged: variables.diverged ?? 0 };
  }

  // ---- what a person can do ----

  // Only explicit scenario inputs of the active processor state are
  // human actions. Its other events belong to the service protocol.
  scenarios(actor) {
    if (this.drive || !actor || !this.world.processors.some(p => p.name === actor.group && p.chart === actor.chart)) return [];
    return accepted(this.world.acceptance[actor.chart], actor.configuration).filter(event => event.startsWith('scenario.'));
  }

  commands() {
    const list = [];
    for (const link of this.links.values()) {
      for (const condition of CONDITIONS) {
        if (condition === link.condition) continue;
        list.push({ name: 'link.condition', args: { link: link.id, condition }, icon: ICONS[condition], group: 'links',
          title: `${link.from ?? 'every part'} to ${link.to} (${link.type}): ${condition}`, target: link.actorID });
      }
    }
    const drivers = new Map(this.world.drivers.map(d => [d.chart, d]));
    for (const actor of this.actors.values()) {
      for (const event of this.scenarios(actor)) {
        list.push({ name: 'processor.send', args: { actor: actor.id, event }, icon: 'zap', group: 'links',
          title: `${actor.name}: ${event.slice(9).replaceAll('-', ' ')}`, target: actor.id });
      }
      if (this.world.processors.some(p => p.chart === actor.chart && p.chooses)) {
        const held = this.taken.has(actor.id);
        list.push({ name: held ? 'processor.release' : 'processor.take', args: {actor:actor.id},
          group:'drivers', icon:'hand', target:actor.id, title:actor.name + (held ? ' · Return control' : ' · Choose next reply') });
      }
      if (!drivers.has(actor.chart)) continue;
      if (drivers.get(actor.chart).chooses) list.push(this.taken.has(actor.id)
        ? { name: 'driver.release', args: { actor: actor.id }, icon: 'hand-helping', group: 'drivers', title: `${actor.name ?? actor.chart}: let it act on its own`, target: actor.id }
        : { name: 'driver.take', args: { actor: actor.id }, icon: 'hand', group: 'drivers', title: `${actor.name ?? actor.chart}: act in its place`, target: actor.id });
      for (const event of accepted(this.world.acceptance[actor.chart], actor.configuration)) {
        list.push({ name: 'driver.send', args: { actor: actor.id, event }, icon: 'hand', group: 'drivers',
          title: `${actor.name ?? actor.chart}: ${event}`, target: actor.id });
      }
    }
    for (const choice of this.questions.values()) {
      const asker = this.actors.get(choice.actor);
      for (const option of choice.options) {
        list.push({ name: 'choice.answer', args: { id: choice.id, value: option.value }, icon: 'message-circle-question', group: 'choices',
          title: `${asker?.name ?? choice.question}: ${words(option.value)}`, target: choice.actor });
      }
    }
    if (this.time.running) list.push({ name: 'clock.pause', args: {}, icon: 'pause', group: 'time', title: 'Pause' });
    if (!this.time.running || this.time.speed !== 1) list.push({ name: 'clock.run', args: { speed: 1 }, icon: 'play', group: 'time', title: 'Run' });
    if (!this.time.running || this.time.speed === 1) list.push({ name: 'clock.run', args: { speed: 10 }, icon: 'fast-forward', group: 'time', title: 'Run ten times as fast' });
    if (!this.time.running && this.nextDeadline !== undefined) list.push({ name: 'clock.step', args: {}, icon: 'step-forward', group: 'time', title: 'One turn (its steps one by one)' });
    if (this.nextDeadline !== undefined) list.push({ name: 'clock.next', args: {}, icon: 'skip-forward', group: 'time', title: `Next timer (in ${duration(this.nextDeadline)})` });
    list.push({ name: 'rewind', args: { at: 0, before: 0 }, icon: 'rotate-ccw', group: 'time', title: 'Start again' });
    for (const entry of this.journal) {
      list.push({ name: 'rewind', args: { at: entry.at, before: entry.index }, icon: 'history', group: 'rewind', title: `Back to before ${entry.name} at ${duration(entry.at)}` });
    }
    for (const { file, record } of kept(this.world)) {
      list.push({ name: 'finding.open', args: { id: basename(file, '.json') }, icon: 'shield-alert', group: 'findings', title: `${record.promise}: ${record.message}` });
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
    if (this.stopped && name !== 'clock.pause') throw new Runaway(this.stopped);
    switch (name) {
      case 'link.once': {
        const link = this.links.get(args.link);
        if (!link || link.chart !== 'link' || this.drive) throw new Error('requires a simulated standard link');
        if (![null, 'refuse', 'drop', 'lose', 'late', 'duplicate', 'hold'].includes(args.outcome)) throw new Error('invalid outcome');
        if (args.event !== undefined && typeof args.event !== 'string') throw new Error('invalid event');
        this.record(name, args);
        this.host.send(BigInt(link.actorID), name, args);
        await this.settle();
        return;
      }
      case 'link.condition': {
        const link = this.links.get(args.link);
        if (!link) throw new Error(`no link ${args.link}`);
        if (!CONDITIONS.includes(args.condition)) throw new Error(`no condition ${args.condition}`);
        this.record(name, args);
        this.host.send(BigInt(link.actorID), 'link.condition', { condition: args.condition });
        await this.settle();
        return;
      }
      case 'processor.send': {
        const actor = this.actors.get(String(args.actor));
        if (!this.scenarios(actor).includes(args.event)) throw new Error('scenario unavailable in this state');
        this.record(name, args);
        this.host.send(BigInt(actor.id), args.event, args.data ?? {});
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
      case 'processor.take':
      case 'processor.release':
      case 'driver.take':
      case 'driver.release': {
        // a person holds the driver's questions to the chooser, or hands them back
        const actor = this.actors.get(String(args.actor));
        const parts = name.startsWith('processor.') ? this.world.processors : this.world.drivers;
        if (!actor || !parts.some((d) => d.name === actor.group && d.chart === actor.chart)) throw new Error(`no matching participant ${args.actor}`);
        if ((name.endsWith('.take')) === this.taken.has(actor.id)) throw new Error(`driver ${actor.name ?? actor.id} is ${name.endsWith('.take') ? 'taken' : 'not taken'} already`);
        this.record(name, args);
        if (name.endsWith('.take')) this.taken.add(actor.id); else this.taken.delete(actor.id);
        this.host.send(BigInt(this.idOf('chooser')), name.endsWith('.take') ? 'take' : 'release', { asker: Address.fromSession(this.system, BigInt(actor.id)).text });
        await this.settle();
        return;
      }
      case 'choice.answer': {
        const choice = this.questions.get(String(args.id));
        if (!choice) throw new Error(`no open question ${args.id}`);
        if (!choice.options.some((o) => JSON.stringify(o.value) === JSON.stringify(args.value))) throw new Error(`${JSON.stringify(args.value)} is not an option of ${choice.question}`);
        this.record(name, args);
        this.host.send(BigInt(this.idOf('chooser')), 'choice.answer', { id: choice.id, value: args.value });
        await this.settle();
        return;
      }
      case 'clock.step': {
        // one turn: the clock moved to the next deadline that takes a step;
        // the hosts run all of its macrosteps (they cannot stop between
        // two), and the UI plays them one at a time from the stream, up
        // to this `turn` event
        if (this.time.running) this.time.pause();
        const from = this.streamedSteps;
        while (this.streamedSteps === from) {
          if (!(await this.time.next())) {
            if (this.streamedSteps === from) throw new Error('nothing is due: no turn to take');
            break;
          }
        }
        this.emit('event', { type: 'turn', at: this.clock.now, steps: this.streamedSteps - from });
        return;
      }
      case 'clock.next': await this.time.next(); return;
      case 'clock.run': this.time.run(Number(args.speed ?? 1)); return;
      case 'clock.pause': this.time.pause(); return;
      default: throw new Error(`no command ${name}`);
    }
  }

  // A person's command, for a rewind (`journal`); one that changes the run
  // beside the chooser's answers is also an input of the run's journal
  // (`inputs`): at its simulated time, after the steps taken so far, with
  // "nothing" as its first option, so a replay re-issues it there and a
  // shrink can drop it like any fault (src/episode.mjs).
  record(name, args) {
    this.journal.push({ index: this.journal.length, at: this.clock.now, name, args });
    if (INPUTS.has(name)) {
      const value = { name, args };
      this.inputs.push({ question: `person ${name}`, value, options: [{ value: null }, { value }], input: true, at: this.clock.now, after: this.stepCount });
    }
  }

  // A new simulation of the same world and seed with the journal's inputs
  // before index `before` (all of them when absent) replayed, its clock at
  // `at`. Its journal is the inputs it replayed.
  async replay({ at, before = this.journal.length } = {}) {
    const next = await Simulation.start(this.world, { seed: this.seed, fuzz: this.fuzz, journal: this.chooserJournal, data: this.data, log: this.log });
    for (const entry of this.journal.slice(0, before)) {
      if (entry.at > at) break;
      await next.advanceTo(entry.at);
      await next.apply(entry.name, entry.args);
    }
    await next.advanceTo(at);
    return next;
  }

  // A kept finding (its file's base name) replayed in a new simulation of
  // its seed and journal, run to its finding (or its horizon), paused.
  async openFinding(id) {
    const found = kept(this.world).find(({ file }) => basename(file, '.json') === id);
    if (!found) throw new Error(`no kept finding ${id}`);
    const { seed, journal, horizon = 600_000 } = found.record;
    const next = await Simulation.start(this.world, { seed, journal, fuzz: { horizon }, data: this.data, log: this.log });
    while (!next.found.length && next.clock.now < horizon && next.nextDeadline !== undefined) {
      await next.advance(Math.min(next.nextDeadline, horizon - next.clock.now) || 1);
    }
    return next;
  }

  // A chart's source by its hash (`describe`'s charts), or undefined.
  chart(hash) {
    const [name, chart] = Object.entries(this.world.charts).find(([, c]) => hashOf(c) === hash) ?? [];
    return chart && { name, source: chart.source };
  }

  // The run's finding `n` in full (`describe`'s findings are summaries), or undefined.
  finding(n) {
    return this.found[n];
  }

  describe() {
    const { world } = this;
    return {
      name: world.name,
      system: world.system,
      seed: this.seed,
      boundary: [...BOUNDARY, ...(this.drive ? ['shadow'] : [])].filter(name => this.idOf(name)),
      meta: world.meta,
      presentation: world.presentation,
      readableSystems: this.readableSystems ?? [],
      applications: world.applications.map((a) => ({ name: a.name, system: a.system, charts: a.charts, meta: a.meta })),
      processors: world.processors.map((p) => ({ name: p.name, type: p.type, chart: p.chart, meta: p.meta })),
      drivers: world.drivers.map((d) => ({ name: d.name, chart: d.chart, count: d.count, meta: d.meta })),
      monitors: world.monitors.map((m) => ({ name: m.name, chart: m.chart, watches: m.watches, subscriptions: m.subscriptions, meta: m.meta })),
      ...(this.watch ? { observers: world.observers.map((o) => ({ name: o.name, chart: o.chart, meta: o.meta })) } : {}),
      links: [...this.links.values()].map((l) => {
        const link = { id: l.id, from: l.from, to: l.to, type: l.type, chart: l.chart, actor: l.actorID, condition: l.condition, conditions: l.conditions, notifications: l.notifications, meta: l.meta };
        if (l.from === null) delete link.from;
        return link;
      }),
      charts: Object.fromEntries(Object.entries(world.charts).map(([name, chart]) => [name, { group: chart.group, hash: hashOf(chart) }])),
      actors: [...this.actors.values()].map(({ segment, ...actor }) => (this.values.has(actor.id) ? { ...actor, variables: this.values.get(actor.id).variables } : actor)),
      findings: this.found.map(({ type, at, actor, cause, promise, key, message }) => ({ type, at, actor, cause, promise, key, message })),
      kept: kept(world).map(({ file, record }) => ({ id: basename(file, '.json'), promise: record.promise, key: record.key, message: record.message, at: record.at })),
      unconnected: world.unconnected ?? [],
      taken: [...this.taken],
      choices: [...this.questions.values()],
      clock: this.time.state(),
    };
  }

  close() {
    if (this.closed) return;
    this.closed = true;
    this.time.running = false;
    this.removeAllListeners('event');
    for (const entry of this.hosts.values()) entry.host?.close();
  }
}

// A chart's hash: the sha256 of its source, kept on the chart.
const hashOf = (chart) => (chart.hash ??= createHash('sha256').update(chart.source ?? '').digest('hex'));

// An option's value as a person reads it: { action: 'publish', slug: 'orders' } is "publish orders".
const words = (value) => (value && typeof value === 'object' ? Object.values(value).map((v) => (typeof v === 'object' ? words(v) : String(v))).join(' ') : String(value));

const ICONS = { up: 'wifi', down: 'wifi-off', slow: 'snail', failing: 'triangle-alert', lossy: 'mail-x', duplicating: 'copy', reordering: 'shuffle' };
