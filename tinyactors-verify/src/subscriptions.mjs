// The trace records individual transitions and assignments. A settled
// context read also sees script mutations that have no assignment span.
// Keep this independent of UI streaming so a headless run is identical.
import { isDeepStrictEqual } from 'node:util';

const payload = data => data && typeof data === 'object' && !Array.isArray(data)
  ? data : data === undefined ? {} : {value:data};

export class Subscriptions {
  sources = new Map();
  outgoing = new Set();
  previous = new Map();
  changed = new Map();
  reads = [];

  constructor(sim) {
    this.sim = sim;
    for (const monitor of sim.world.monitors) {
      for (const sub of monitor.subscriptions) {
        if (!sub.on) continue;
        if (sub.on === 'send') for (const event of sub.events) this.outgoing.add(event);
        if (!this.sources.has(sub.from)) this.sources.set(sub.from, []);
        this.sources.get(sub.from).push({...sub, monitor:monitor.name});
      }
    }
  }

  // An actor may be addressed individually or through its application.
  rules(actor) {
    if (!actor || !this.sources.size) return [];
    const group = this.sources.get(actor.group);
    const own = actor.name !== actor.group && this.sources.get(actor.name);
    return own && group ? [...group,...own] : own || group || [];
  }

  emit(actor, rules, on, name, data, cause) {
    const deliveries = new Map();
    for (const rule of rules) {
      if (rule.on !== on) continue;
      const accept = on === 'change' ? rule.data === name : rule.states
        ? rule.states.includes(name) : rule.events.includes(name);
      if (!accept) continue;
      const kind = rule.as ?? (rule.states ? on : name);
      let delivery = deliveries.get(kind);
      if (!delivery) deliveries.set(kind, delivery = {source:rule.from, targets:new Set()});
      delivery.targets.add(rule.monitor);
    }
    for (const [kind,{source,targets}] of deliveries) {
      const micro = this.sim.trace.lastMicro.get(cause);
      const traceparent = micro && `00-${'0'.repeat(31)}1-${this.sim.trace.alias(micro)}-01`;
      const fact = {...payload(data), kind, source, actor:actor.id, on, _targets:[...targets]};
      this.sim.host.send(BigInt(this.sim.episode), 'observation', fact, traceparent ? {traceparent} : undefined);
    }
  }

  lifecycle(actor, event, data = {}, cause) {
    const rules = this.rules(actor);
    if (rules.length) this.emit(actor, rules, 'lifecycle', event, {...data, action:event}, cause);
    if (event === 'ended') {
      this.previous.delete(actor.id);
      this.changed.delete(actor.id);
    }
  }

  step(actor, step) {
    if (!this.sources.size) return;
    // A fake replied before the fault policy could delay or lose the
    // answer. Its application-defined event is inside the link envelope.
    if (this.outgoing.size && step.chart === 'link' && ['world.answer','world.progress'].includes(step.event?.name)) {
      const sender = this.sim.known.get(this.sim.trace.actorOfStep.get(step.cause));
      const {event,data} = step.event.data ?? {};
      if (sender && event) this.emit(sender,this.rules(sender),'send',event,{...payload(data),event},step.cause);
    }
    const rules = this.rules(actor);
    if (!rules.length) return;
    const emit = (on,name,data) => this.emit(actor,rules,on,name,data,step.id);
    if (step.event) emit('receive',step.event.name,step.event.data);
    for (const state of step.exited) emit('exit',state,{state});
    for (const state of step.entered) emit('enter',state,{state});
    if (rules.some(r => r.on === 'send')) for (const send of step.sends) {
      if (this.outgoing.has(send.event)) emit('send',send.event,{...payload(send.data),event:send.event,target:send.target});
    }
    if (rules.some(r => r.on === 'change')) {
      for (const [key,value] of Object.entries(step.assigned ?? {})) {
        if (rules.some(r => r.data === key)) this.change(actor,rules,key,value,step.id,!!step.event);
      }
      this.changed.set(actor.id,{actor,rules,cause:step.id});
    }
  }

  change(actor,rules,key,after,cause,notify) {
    if (!this.previous.has(actor.id)) this.previous.set(actor.id,new Map());
    const values = this.previous.get(actor.id);
    const before = values.get(key);
    values.set(key,after);
    if (notify && !isDeepStrictEqual(before,after)) {
      this.emit(actor,rules,'change',key,{key,before,after},cause);
      return true;
    }
    return false;
  }

  async context(actor) {
    const entry = this.sim.hosts.get(actor.host);
    if (!entry) return undefined;
    try {
      return (await entry.host.actorContext({session:BigInt(actor.id)})).variables;
    } catch { return undefined; } // the actor ended during the turn
  }

  async flush() {
    let more = false;
    for (const {actor,rules,cause} of this.changed.values()) {
      const variables = await this.context(actor);
      if (!variables) continue;
      for (const key of new Set(rules.filter(r => r.on === 'change').map(r => r.data))) {
        const known = this.previous.get(actor.id)?.has(key);
        if (this.change(actor,rules,key,variables[key],cause,known)) more = true;
      }
    }
    this.changed.clear();
    for (const send of this.reads.splice(0)) {
      const name = send.data?.actor;
      const actors = [...this.sim.actors.values()];
      const named = actors.filter(a => a.name === name);
      const actor = this.sim.actors.get(String(name)) ?? (named.length === 1 ? named[0] : undefined);
      const live = actor?.host?.startsWith('live:') && this.sim.liveReading;
      let reading;
      try { if (live) reading = await live(actor.id); } catch { /* peer unavailable */ }
      const variables = reading?.variables ?? (actor && await this.context(actor));
      try {
        send.answer(send.event,variables ? {actor:actor.id,name:actor.name,configuration:reading?.configuration ?? actor.configuration,variables}
          : {actor:name,unavailable:true});
      } catch { /* the requesting monitor ended */ }
      more = true;
    }
    return more;
  }
}
