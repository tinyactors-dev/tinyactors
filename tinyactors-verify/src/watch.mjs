// Watch mode: a live tinyactors host's OTLP traces turned into the stream's
// steps and the monitors' observations, so the picture and the promises
// that judge a simulation judge a running system.
//
// The live host sends its traces as OTLP/HTTP (an ExportTraceServiceRequest,
// `POST /v1/traces`); its telemetry handler posts each request it makes
// (a `flushInterval` sends them about as they happen). Verify runs a
// simulation in watch mode beside it (src/simulation.mjs, `watch`): the
// episode, the boundary monitors and the world's monitors, on a clock run
// in real time; no application, processor, link or driver, since the live
// system has its own. The live spans go through a `Trace` of their own:
//
// - a live actor's id is `<system>/<session>` (the world's first
//   application's system), so it never meets the ids of Verify's host;
// - a send on an I/O processor is a `forwarded` observation {key, link:
//   its type, id: the send's id, type, request}. The core's trace does not
//   name a send's type (tinyactors:tinyactors:24), so it is read from the
//   world's images: a send of the application's charts that the
//   disassembly shows with a type, of that event, without a target;
// - the step that takes the processor's answer is its `answered`
//   observation, with `answer` the event it took: the answer carries the
//   send's sendid back to the actor that sent it, and the send's trace
//   context, so the step's cause is the sending step (an answer to a send
//   without a sendid is matched by that cause);
// - a step taking error.execution or error.platform is an `error`
//   observation {key: the chart, event, count}.
//
// A step whose cause is outside the host (a request's traceparent) waits
// for it like any step, and is let out without it a moment later.

import { decodeTraces } from '@tinyactors/node';
import { Simulation } from './simulation.mjs';
import { sendTypes } from './surface.mjs';
import { Trace } from './trace.mjs';

const LATE = 2000; // how long a step waits for a cause from another batch, in real milliseconds

export class Watch {
  // speed: how fast its clock runs against real time (1: as the live host's)
  static async start(world, { log = () => {}, data = true, speed = 1 } = {}) {
    const typed = new Map();
    for (const application of world.applications) {
      if (!application.image) continue;
      for (const send of await sendTypes(application.image)) {
        for (const event of send.events) typed.set(`${send.chart} ${event}`, send.type);
      }
    }
    const simulation = await Simulation.start(world, { watch: true, data, log });
    simulation.time.run(speed);
    return new Watch(simulation, typed);
  }

  constructor(simulation, typed) {
    this.simulation = simulation;
    this.typed = typed;
    this.system = simulation.world.applications[0]?.system ?? 'live';
    this.names = new Map();      // a live actor's name → its id
    this.forwarded = new Map();  // `<actor> <ask>` → its `forwarded` observation
    this.bySteps = new Map();    // a step → its asks without a sendid, oldest first
    this.errors = new Map();     // a chart → its error events so far
    this.spans = 0;
    this.trace = new Trace({
      actorOf: (target) => this.actorOf(target),
      // a live step at its own time: milliseconds since the first span watched
      timeOf: (span) => {
        const ms = Number(BigInt(span.start) / 1_000_000n);
        this.origin ??= ms - this.simulation.clock.now;
        return Math.max(0, ms - this.origin);
      },
      on: {
        actor: (actor) => this.onActor(actor),
        step: (step) => this.onStep(step),
        ended: (ended) => this.simulation.onEnded(ended),
      },
    });
  }

  id(session) {
    return `${this.system}/${session}`;
  }

  // A send's target, an address of the live system, as a live actor's id.
  actorOf(target) {
    const text = String(target);
    const session = /#_scxml_(\d+)$/.exec(text)?.[1];
    if (session) return this.id(session);
    const name = /\/@([^/?#]+)$/.exec(text)?.[1];
    return name && this.names.get(decodeURIComponent(name));
  }

  onActor(actor) {
    if (actor.name) this.names.set(actor.name, actor.id);
    this.simulation.onActor({ ...actor, host: 'live' });
  }

  onStep(step) {
    // an actor spawned before the watch began: known from its first step
    if (!this.simulation.actors.has(step.actor)) this.simulation.onActor({ id: step.actor, chart: step.chart, host: 'live', at: step.at, configuration: step.configuration });
    this.simulation.onStep(step);
    for (const send of step.sends) {
      const type = this.typed.get(`${step.chart} ${send.event}`);
      if (!type || send.target !== step.actor || send.delay !== undefined) continue;
      const observation = { kind: 'forwarded', key: `${type} ${send.id}`, link: type, id: send.id, type, request: send.event, actor: step.actor };
      this.forwarded.set(this.ask(step.actor, send.sendid ?? `${step.id} ${send.event}`), observation);
      if (send.sendid === undefined) (this.bySteps.get(step.id) ?? this.bySteps.set(step.id, []).get(step.id)).push(send.event);
      this.observe(observation);
    }
    // an answer carries its ask's sendid; one without names no ask, and is
    // the answer to the oldest open ask without one of the step that caused it
    const unnamed = step.event?.sendid === undefined && step.cause && this.bySteps.get(step.cause)?.shift();
    const answer = step.event && this.ask(step.actor, step.event.sendid ?? (unnamed ? `${step.cause} ${unnamed}` : undefined));
    const asked = answer && this.forwarded.get(answer);
    if (asked) {
      this.forwarded.delete(answer);
      this.observe({ ...asked, kind: 'answered', answer: step.event.name });
    }
    const event = step.event?.name ?? '';
    if (event === 'error.execution' || event.startsWith('error.execution.') || event === 'error.platform' || event.startsWith('error.platform.')) {
      const count = (this.errors.get(step.chart) ?? 0) + 1;
      this.errors.set(step.chart, count);
      this.observe({ kind: 'error', key: step.chart, event, count });
    }
  }

  // An ask of `actor` by the send's id (`sendid`), which its processor's
  // answer carries back; a send without one by its id in the trace.
  ask(actor, id) {
    return id === undefined ? undefined : `${actor} ${id}`;
  }

  // An observation for the episode, which hands it to every monitor.
  observe(data) {
    this.simulation.host.send(BigInt(this.simulation.episode), 'observation', data);
  }

  // One OTLP/HTTP traces request of the live host.
  async receive(bytes) {
    const spans = decodeTraces(bytes).map((span) => {
      const session = span.attributes['scxml.session_id'];
      return { ...span, host: 'live', attributes: session === undefined ? span.attributes : { ...span.attributes, 'scxml.session_id': this.id(session) } };
    });
    this.spans += spans.length;
    await this.simulation.exclusive(async () => {
      this.trace.ingest(spans, this.simulation.clock.now);
      await this.simulation.settle();
    });
    clearTimeout(this.late);
    this.late = setTimeout(() => {
      if (this.simulation.closed) return;
      this.simulation.exclusive(async () => {
        this.trace.flush(this.simulation.clock.now);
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
