// The core's trace as the stream's events. Each macrostep span is a `step`;
// its microsteps give the transitions, the states exited and entered and
// the sends; its parent span (the microstep that sent the event it took,
// the trace context crossing every send, the relay's included) gives its
// `cause` and `message`. `scxml.spawned` is an `actor`, `scxml.destroyed`
// an `ended`.

const KIND = 'tinyactors.span.kind';
const KEEP = 200_000; // spans remembered for causes; the oldest go first

function remember(map, key, value) {
  map.set(key, value);
  if (map.size > KEEP) map.delete(map.keys().next().value);
}

// "s → w on go", " → s" (an initial transition), "up on link.request" (targetless).
export function parseTransition(text) {
  const [, source, targets, event] = /^(.*?)(?: → (.*?))?(?: on (.+))?$/.exec(text);
  const transition = { source: source.trim() || null, targets: targets ? targets.trim().split(/\s+/) : [] };
  if (event) transition.event = event;
  return transition;
}

const json = (text) => {
  if (typeof text !== 'string') return text;
  try { return JSON.parse(text); } catch { return text; }
};

export class Trace {
  // actorOf(target text) → an actor id or undefined; on.actor, on.step, on.ended.
  constructor({ actorOf, on }) {
    this.actorOf = actorOf;
    this.on = on;
    this.macroOf = new Map();   // microstep span → macrostep span
    this.actorOfStep = new Map(); // macrostep span → actor id
    this.sendsOf = new Map();   // microstep span → its sends
    this.relayedFrom = new Map(); // microstep span → [{ event, type, target }] from the relay
    this.failures = new Map();    // `${send span} ${sender}` → the link's microstep span that failed it
  }

  failed(sendSpan, sender, linkSpan) {
    if (sendSpan && linkSpan) remember(this.failures, `${sendSpan} ${sender}`, linkSpan);
  }

  // The span an event's step continues: a failure's is the link's step.
  parentOf(span) {
    const a = span.attributes;
    if (span.parent && String(a['scxml.event.name']).startsWith('error.communication')) {
      return this.failures.get(`${span.parent} ${a['scxml.session_id']}`) ?? span.parent;
    }
    return span.parent;
  }

  relayed(span, record) {
    if (!span) return;
    const list = this.relayedFrom.get(span) ?? [];
    list.push(record);
    remember(this.relayedFrom, span, list);
  }

  // The step a span belongs to (a microstep's macrostep, or the macrostep).
  stepOf(span) {
    return this.macroOf.get(span) ?? (this.actorOfStep.has(span) ? span : undefined);
  }

  ingest(spans, now) {
    const micro = new Map();
    const macro = [];
    for (const span of spans) {
      const kind = span.attributes[KIND];
      if (kind === 'microstep') {
        remember(this.macroOf, span.span, span.parent);
        if (!micro.has(span.parent)) micro.set(span.parent, []);
        micro.get(span.parent).push(span);
      } else if (kind === 'macrostep') {
        macro.push(span);
      } else if (kind === 'spawned') {
        const parentStep = span.parent && this.stepOf(span.parent);
        this.on.actor({
          id: String(span.attributes['scxml.session_id']),
          name: span.attributes['tinyactors.actor.name'],
          chart: span.attributes['tinyactors.chart.name'],
          segment: span.scope?.attributes?.['tinyactors.system'],
          parent: parentStep ? this.actorOfStep.get(parentStep) : undefined,
          at: now,
        });
      }
    }
    for (const span of macro) remember(this.actorOfStep, span.span, String(span.attributes['scxml.session_id']));

    // Causes before effects, and each actor's steps in order: a step waits
    // for its actor's previous step and for the step that caused it.
    const pending = new Map(macro.map((span) => [span.span, span]));
    const key = (span, offset = 0) => `${span.attributes['scxml.session_id']}:${span.attributes['scxml.macrostep'] + offset}`;
    const byActorStep = new Map(macro.map((span) => [key(span), span]));
    const emit = (span) => {
      if (!pending.has(span.span)) return;
      pending.delete(span.span);
      const before = byActorStep.get(key(span, -1));
      if (before) emit(before);
      const parent = this.parentOf(span);
      const cause = parent && this.macroOf.get(parent);
      if (cause && pending.has(cause)) emit(pending.get(cause));
      this.on.step(this.step(span, micro.get(span.span) ?? [], now));
    };
    for (const span of [...macro].sort((a, b) => (a.start < b.start ? -1 : a.start > b.start ? 1 : 0))) emit(span);

    for (const span of spans) {
      if (span.name === 'scxml.destroyed') this.on.ended({ id: String(span.attributes['scxml.session_id']), at: now });
    }
  }

  step(span, microsteps, now) {
    const a = span.attributes;
    const actor = String(a['scxml.session_id']);
    const step = { type: 'step', id: span.span, at: now, actor, chart: a['tinyactors.chart.name'] };
    if (a['scxml.event.name'] !== undefined) {
      step.event = { name: a['scxml.event.name'] };
      if (a['scxml.event.data'] !== undefined) step.event.data = json(a['scxml.event.data']);
    }
    const parent = this.parentOf(span);
    const cause = parent && this.macroOf.get(parent);
    if (cause) step.cause = cause;
    const exited = [];
    const entered = [];
    const transitions = [];
    const sends = [];
    for (const micro of microsteps.sort((x, y) => x.attributes['scxml.microstep'] - y.attributes['scxml.microstep'])) {
      const m = micro.attributes;
      exited.push(...(m['scxml.state.exited'] ?? []));
      entered.push(...(m['scxml.state.entered'] ?? []));
      transitions.push(...(m['scxml.transition'] ?? []).map(parseTransition));
      const relayed = [...(this.relayedFrom.get(micro.span) ?? [])];
      const own = [];
      micro.events.filter((event) => event.name === 'scxml.sent').forEach((event, index) => {
        const e = event.attributes;
        const send = { id: `${micro.span}.${index}`, event: e['scxml.event.name'] };
        const through = relayed.findIndex((record) => record.event === send.event);
        if (through >= 0) {
          const [record] = relayed.splice(through, 1);
          send.type = record.type;
          send.target = record.target;
        } else if (e['scxml.send.target'] !== undefined) {
          const target = this.actorOf(e['scxml.send.target']);
          if (target) send.target = target;
        } else {
          send.target = actor; // no target: the actor itself (a delayed send, a raise)
        }
        if (e['scxml.send.delay_ns'] !== undefined) send.delay = Number(e['scxml.send.delay_ns']) / 1e6;
        own.push(send);
      });
      remember(this.sendsOf, micro.span, own);
      sends.push(...own);
    }
    if (parent && step.event) {
      const candidates = this.sendsOf.get(parent) ?? [];
      const message = candidates.find((s) => s.target === actor && s.event === step.event.name)
        ?? candidates.find((s) => s.target === actor)
        ?? candidates.find((s) => s.event === step.event.name);
      if (message) step.message = message.id;
    }
    Object.assign(step, { exited, entered, transitions, sends, configuration: a['scxml.state'] ?? [] });
    return step;
  }
}
