import { text } from './presentation.js';
// The overview and waterfall share a definition of the participants.
// The full trace stays in Store even when a relay is folded away.
export const escape = value => String(value ?? '').replace(/[&<>"']/g, c =>
  ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
export const human = text => String(text ?? '').replace(/[._-]/g, ' ').replace(/^./, c => c.toUpperCase());
export const chartOf = a => /^[a-zA-Z][a-zA-Z0-9._-]{0,63}$/.test(a?.chart ?? '') ? a.chart : 'actor';

export function identity(actor, charts) {
  const chart = chartOf(actor);
  const session = String(actor?.id ?? '').match(/(?:^|\/)([0-9]+)$/)?.[1];
  const label = charts?.[chart]?.title || human(chart);
  return session ? label + ' ' + session : charts?.[chart]?.title || chart;
}

export const clock = ms => [Math.floor(ms / 3600000), Math.floor(ms / 60000) % 60, Math.floor(ms / 1000) % 60].map(n => String(n).padStart(2, '0')).join(':');
// A question offers named events. Keep large payloads (such as note bodies)
// in the structured step detail, never in the lane label.
export function action(value, docs = {}, spec) {
  if (typeof value === 'string' && docs[value]?.title) return docs[value].title;
  if (typeof value?.event !== 'string') return text(value);
  const {event,data} = value;
  const button = spec?.buttons?.find(r => r.event === event);
  const label = button?.label || docs[event]?.title || human(event);
  const key = button && data?.[spec.parameter];
  if (key) return label + ' ' + key;
  const args = Object.values(data ?? {}).map(text).join(' · ');
  return args ? label + ' · ' + args : label;
}

export function eventName(event, docs, spec) {
  if (event?.name === 'chosen') return action(event.data?.value,docs,spec);
  if (docs?.[event?.name] && !docs[event.name]['x-internal']) {
    return action({event:event.name,data:event.data},docs,spec);
  }
  return event?.name || 'start';
}
export const boundary = {
  unanswered: 'Requests receive an answer in time', answers: 'Replies match the service contract',
  errors: 'Charts run without execution errors', shadow: 'Live replies match the simulation',
};
export function important(store, actor) {
  const part = store.part(actor?.group);
  return ['application', 'driver'].includes(part?.kind) || !!part?.meta?.['v:highlight'];
}
export function group(actor) {
  const name = actor.name || actor.group;
  return name?.includes('.') ? name.split('.')[0] : actor.group;
}
export function participants(store) {
  const groups = new Map();
  for (const a of store.actors.values()) {
    if (a.ended != null || !important(store, a)) continue;
    const part = store.part(a.group);
    const label = store.mode === 'live' && part.kind === 'application' ? a.chart : part.kind === 'processor' ? part.meta['html:title'] || a.group : group(a);
    if (!groups.has(label)) groups.set(label, []);
    groups.get(label).push(a);
  }
  const score = actors => actors.some(a => store.part(a.group).meta['v:highlight']) ? 0 :
    actors.some(a => store.part(a.group).kind === 'application') ? 1 : 2;
  return [...groups].sort((a,b) => score(a[1]) - score(b[1]));
}

export function monitors(store) {
  const actors = [...store.actors.values()];
  return [...store.parts.values()].filter(p => p.kind === 'monitor')
    .concat(store.boundary.map(name => ({ name, meta: {} }))).map(p => {
      const actor = actors.find(a => a.name === p.name && (a.group === p.name || a.group === 'verify'));
      const findings = store.findings.filter(f => (actor && f.actor === actor.id) || (!f.actor && f.promise === p.name));
      return { label: p.meta['html:title'] ?? boundary[p.name] ?? human(p.name), actor, findings };
    });
}

export function waterfall(store, { all = false, start, focus, events, charts = store.presentation?.charts } = {}) {
  const steps = store.stepList;
  const begin = start != null ? steps.findIndex(s => s.id === start) + 1 : 0;
  const faults = new Map();
  for (const o of store.observations) {
    if (o.cause != null && (['lost','dropped','refused','error'].includes(o.kind) ||
      (o.kind === 'forwarded' && o.data?.outcome && o.data.outcome !== 'deliver'))) faults.set(o.cause, o);
  }
  const visible = s => all || important(store, store.actors.get(s.actor)) || faults.has(s.id);
  // Display names can coincide, particularly after a restart. Only the
  // session ID defines a lane or participates in a focus comparison.
  const lane = s => {
    const a = store.actors.get(s.actor);
    return faults.get(s.id)?.data?.link || (store.mode === 'live' && a ? identity(a,charts) : a?.name || a?.chart || s.chart || String(s.actor));
  };
  const rows = [];
  for (const step of steps.slice(begin)) {
    if (!visible(step)) continue;
    let parent = store.steps.get(step.cause);
    const seen = new Set();
    while (parent && !visible(parent) && !seen.has(parent.id)) {
      seen.add(parent.id);
      parent = store.steps.get(parent.cause);
    }
    const actor = store.actors.get(step.actor);
    const fault = faults.get(step.id);
    const label = fault ? [fault.data?.request, fault.kind === 'forwarded' ? fault.data.outcome : fault.kind].filter(Boolean).join(' · ') :
      eventName(step.event,events?.[actor?.chart],charts?.[actor?.chart]?.controls);
    const fromID = String(parent?.actor ?? step.actor);
    const toID = String(step.actor);
    if (focus != null && focus !== '' && fromID !== String(focus) && toID !== String(focus)) continue;
    rows.push({ step, actor, fault, from: lane(parent ?? step), to: lane(step), fromID, toID, label, parent });
  }
  return rows;
}
