// Watch mode: live tinyactors hosts' OTLP traces turned into the stream's
// steps and the monitors' observations, so the picture and the promises
// that judge a simulation judge running systems.
//
// Each live host posts each OTLP traces request it makes to `POST
// /v1/traces` (OTLP/HTTP: an ExportTraceServiceRequest); its telemetry
// config names it with the resource attribute `service.name`, its system
// id, which is an application's `system` in the world file (a request
// without one is the world's first application's). Verify runs a
// simulation in watch mode beside them (src/simulation.mjs, `watch`): the
// episode, the boundary monitors, the world's monitors and observers, on a
// clock run in real time; no application, processor, link or driver, since
// the live systems have their own. The live spans are read by the
// simulation's own trace, so one cause runs from a live step to an
// observer's step and on to a monitor's, and from one live system to
// another (a send keeps its trace context across hosts):
//
// - a live actor's id is `<system>/<session>`, its system the host's;
// - a send on an I/O processor is a `forwarded` observation {key, link:
//   its type, id: the send's id, type, request, actor}. The trace names
//   its type as `scxml.send.type`, falling back to the world's images'
//   disassembly for hosts built before tinyactors:tinyactors:24 (a send
//   of the application's charts that the disassembly shows with a type,
//   of that event—or `*` when sent by `eventexpr`—without a target);
// - the step that takes the processor's answer is its `answered`
//   observation, with `answer` the event it took: the answer carries the
//   send's sendid back to the actor that sent it, and the send's trace
//   context, so the step's cause is the sending step: matched by both,
//   then by the sendid (oldest first), and a send without a sendid by
//   that cause;
// - a step taking error.execution or error.platform is an `error`
//   observation {key: the chart, event, count};
// - every live step goes to each `<observer>` of the world as `live.step`
//   (its cause the live step), which turns it into the observations the
//   world's monitors read.
//
// A step whose cause is outside the hosts (a request's traceparent) waits
// for it like any step, and is let out without it a moment later.

import { decodeTraces } from '@tinyactors/node';
import { Simulation } from './simulation.mjs';
import { sendTypes } from './surface.mjs';

const LATE = 2000; // how long a step waits for a cause from another batch, in real milliseconds

export class Watch {
  // speed: how fast its clock runs against real time (1: as the live hosts')
  static async start(world, { log = () => {}, data = true, speed = 1 } = {}) {
    const typed = new Map(); // `<system> <chart> <event>` → the send's type
    for (const application of world.applications) {
      if (!application.image) continue;
      for (const send of await sendTypes(application.image)) {
        // an event of an expression (`eventexpr`) is known only when sent: `*`
        for (const event of send.events) typed.set(`${application.system} ${send.chart} ${event.startsWith('`') ? '*' : event}`, send.type);
      }
    }
    const simulation = await Simulation.start(world, { watch: true, data, log });
    const watch = new Watch(simulation, typed);
    simulation.live = watch;
    simulation.time.run(speed);
    return watch;
  }

  constructor(simulation, typed) {
    this.simulation = simulation;
    this.typed = typed;
    this.system = simulation.world.applications[0]?.system ?? 'live';
    this.names = new Map();      // `<system> <name>` → a live actor's id
    this.open = [];              // the asks not answered yet, oldest first: { actor, step, sendid, observation }
    this.errors = new Map();     // a chart → its error events so far
    this.spans = 0;
    this.traces = new Map();     // a live span → its trace, for the traceparent of what Verify does about it
    this.systems = new Set();    // the live systems heard from
  }

  isLive(id) {
    return String(id).includes('/');
  }

  systemOf(id) {
    return String(id).slice(0, String(id).indexOf('/'));
  }

  // A live step at its own time: milliseconds since the first span watched.
  timeOf(span) {
    const ms = Number(BigInt(span.start) / 1_000_000n);
    this.origin ??= ms - this.simulation.clock.now;
    return Math.max(0, ms - this.origin);
  }

  // A send's target, an address of a live system, as a live actor's id;
  // undefined for an address no live system has.
  actorOf(target) {
    const text = String(target);
    const system = /^tinyactors:\/\/([^/]+)\//.exec(text)?.[1];
    const session = /#_scxml_(\d+)$/.exec(text)?.[1];
    if (session && (system ? this.systems.has(system) : this.systems.size)) return `${system ?? this.system}/${session}`;
    const name = /\/@([^/?#]+)$/.exec(text)?.[1];
    return name && this.names.get(`${system ?? this.system} ${decodeURIComponent(name)}`);
  }

  onActor(actor) {
    if (actor.name) this.names.set(`${this.systemOf(actor.id)} ${actor.name}`, actor.id);
    this.simulation.onActor({ ...actor, host: `live:${this.systemOf(actor.id)}` });
  }

  onStep(step) {
    const system = this.systemOf(step.actor);
    // an actor spawned before the watch began: known from its first step
    if (!this.simulation.actors.has(step.actor)) this.simulation.onActor({ id: step.actor, chart: step.chart, host: `live:${system}`, at: step.at, configuration: step.configuration });
    this.simulation.onStep(step);
    // the world's observers turn what the live actors did into observations
    for (const observer of this.simulation.world.observers) {
      const id = this.simulation.idOf(observer.name);
      if (!id) continue;
      this.simulation.host.send(BigInt(id), 'live.step', {
        actor: step.actor, system, name: this.simulation.actors.get(step.actor)?.name ?? null, chart: step.chart,
        event: step.event?.name ?? null, data: step.event?.data ?? null, entered: step.entered,
        sends: step.sends.map((send) => ({ event: send.event })), assigned: step.assigned ?? null,
      }, { traceparent: this.traceparent(step) });
    }
    for (const send of step.sends) {
      const type = send.type ?? (send.target === step.actor
        ? (this.typed.get(`${system} ${step.chart} ${send.event}`) ?? this.typed.get(`${system} ${step.chart} *`))
        : undefined);
      if (!type || send.delay !== undefined) continue;
      const link = this.linkOf(system, type);
      const observation = { kind: 'forwarded', key: `${type} ${send.id}`, link, id: send.id, type, request: send.event, actor: step.actor, notification: !!this.simulation.links.get(link)?.notifications };
      this.open.push({ actor: step.actor, step: step.id, sendid: send.sendid, observation });
      this.observe(observation, step);
    }
    const asked = step.event && this.answered(step);
    if (asked) this.observe({ ...asked, kind: 'answered', answer: step.event.name }, step);
    const event = step.event?.name ?? '';
    if (event === 'error.execution' || event.startsWith('error.execution.') || event === 'error.platform' || event.startsWith('error.platform.')) {
      const count = (this.errors.get(step.chart) ?? 0) + 1;
      this.errors.set(step.chart, count);
      this.observe({ kind: 'error', key: step.chart, event, count }, step);
    }
  }

  // The world's link a live send of `type` goes through: the one from the
  // system's application of that type (else from anyone), else the type.
  linkOf(system, type) {
    const from = this.simulation.world.applications.find((a) => a.system === system)?.name;
    const links = this.simulation.world.links.filter((link) => link.type === type);
    return (links.find((link) => link.from === from) ?? links.find((link) => link.from === null))?.id ?? type;
  }

  // A live step as the parent of what Verify does about it: its last
  // microstep, as a send of it would be, under a span id of its own (two
  // systems' spans may share an id and a trace).
  traceparent(step) {
    const micro = this.simulation.trace.lastMicro.get(step.id);
    if (!micro) return undefined;
    const trace = this.traces.get(String(micro).replace(/-\d+$/, '')) ?? `${'0'.repeat(31)}1`;
    return `00-${trace}-${this.simulation.trace.alias(micro)}-01`;
  }

  // The open ask `step` answers, taken off the open ones, or undefined. An
  // answer comes to the actor that asked and carries the ask's `sendid`
  // back; a chart may give several asks one sendid (a press's `step`), so
  // the ask of the step that caused the answer (the processor keeps the
  // send's trace context) comes first, then the oldest of that sendid. An
  // ask without a sendid is answered by a step it caused.
  answered(step) {
    const mine = (ask) => ask.actor === step.actor;
    const { sendid } = step.event;
    const at = sendid !== undefined
      ? [(a) => mine(a) && a.sendid === sendid && a.step === step.cause, (a) => mine(a) && a.sendid === sendid]
      : [(a) => mine(a) && a.sendid === undefined && step.cause !== undefined && a.step === step.cause];
    for (const test of at) {
      const i = this.open.findIndex(test);
      if (i >= 0) return this.open.splice(i, 1)[0].observation;
    }
    return undefined;
  }

  // An observation for the episode, which hands it to every monitor, caused by the live step.
  observe(data, step) {
    this.simulation.host.send(BigInt(this.simulation.episode), 'observation', data, { traceparent: this.traceparent(step) });
  }

  // One OTLP/HTTP traces request of a live host.
  async receive(bytes) {
    const spans = decodeTraces(bytes).map((span) => {
      const system = String(span.resource?.['service.name'] ?? this.system);
      this.systems.add(system);
      if (this.traces.size > 100000) this.traces.clear();
      this.traces.set(span.span, span.trace);
      const session = span.attributes['scxml.session_id'];
      return { ...span, host: 'live', generation: `live:${system}`, attributes: session === undefined ? span.attributes : { ...span.attributes, 'scxml.session_id': `${system}/${session}` } };
    });
    this.spans += spans.length;
    await this.simulation.exclusive(async () => {
      this.simulation.trace.ingest(spans, this.simulation.clock.now);
      await this.simulation.settle();
    });
    clearTimeout(this.late);
    this.late = setTimeout(() => {
      if (this.simulation.closed) return;
      this.simulation.exclusive(async () => {
        this.simulation.trace.flush(this.simulation.clock.now);
        await this.simulation.settle();
      }).catch((error) => this.simulation.log(`watch: ${error.stack}`));
    }, LATE);
    this.late.unref?.();
    return spans.length;
  }

  close() {
    clearTimeout(this.late);
    this.simulation.close();
  }
}
