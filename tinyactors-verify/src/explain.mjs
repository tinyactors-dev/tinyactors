// A finding as text an agent acts on: every step it depends on, oldest
// first, each actor by its name.
//
// A step depends on its cause (the step that sent what it took) and on
// its actor's previous step (which left the state it acted from): the
// second edge is what brings in a far end's earlier work, such as the
// first charge whose answer a link lost. The previous-step edge is not
// followed for Verify's bookkeeping actors (the chooser, the episode, the
// boundary monitors: group `verify`), whose earlier steps explain nothing
// about the application; their steps on the cause chain are kept, and a
// chooser's answer is printed at the step that took it ("chose lose").

import { label } from './episode.mjs';

const LIMIT = 80;

// The steps `cause` depends on, in the run's order.
//
// An operator's restart is a step of the run too: an actor it restored
// acts next from the state the snapshot held, so its next step depends on
// the restart, and the restart on its cause (the operator's step) and on
// each restored actor's last step before the snapshot.
export function dependencies(run, cause) {
  const byID = new Map(run.steps.map((step, index) => [step.id, { step, index }]));
  const previous = new Map(); // step id → the steps it acted from
  const last = new Map();
  const history = new Map();  // actor → its steps so far [{ id, at }]
  for (const step of run.steps) {
    if (step.type === 'operator') {
      const from = (step.actors ?? []).map((actor) => (history.get(actor) ?? []).filter((s) => step.from !== null && s.at <= step.from).at(-1)?.id);
      previous.set(step.id, from.filter(Boolean));
      for (const actor of step.actors ?? []) last.set(actor, step.id);
      continue;
    }
    if (last.has(step.actor)) previous.set(step.id, [last.get(step.actor)]);
    last.set(step.actor, step.id);
    if (!history.has(step.actor)) history.set(step.actor, []);
    history.get(step.actor).push({ id: step.id, at: step.at });
  }
  const seen = new Set();
  const stack = cause ? [cause] : [];
  while (stack.length) {
    const id = stack.pop();
    if (seen.has(id) || !byID.has(id)) continue;
    seen.add(id);
    const { step } = byID.get(id);
    if (step.cause) stack.push(step.cause);
    const group = run.actors.get(step.actor)?.group;
    if (group !== 'verify' || step.type === 'operator') stack.push(...(previous.get(id) ?? []));
  }
  return [...seen].map((id) => byID.get(id)).sort((a, b) => a.index - b.index).map(({ step }) => step);
}

// One step as a line: when, who, what it took, what it chose or what the
// link reported, the states it left and entered.
function line(step, run, observed) {
  if (step.type === 'operator') {
    const from = step.from === null || step.from === undefined ? 'with nothing remembered' : `from its snapshot at ${step.from} ms`;
    const how = { restart: `restarted (a snapshot, restored at once)${step.from === null ? ' with nothing remembered' : ''}`,
      crash: `crashed and started again ${from}`, rebuild: 'rebuilt from its images', deploy: 'deployed its next version' }[step.action] ?? `${step.action} taken`;
    return `${String(step.at).padStart(8)} ms  ${step.application} ${how}`;
  }
  const who = label(run.actors.get(step.actor), step.actor);
  const event = step.event?.name ?? '(start)';
  const data = step.event?.data ?? {};
  let what = step.event ? `took ${event}` : 'started';
  if (event === 'chosen' && data.value !== undefined) what = `chose ${JSON.stringify(data.value).replace(/^"|"$/g, '')} (${data.question})`;
  else if (event === 'link.request') {
    // a request too large for the trace's values comes as cut text, not data
    what = typeof data === 'object' && data !== null && data.event
      ? `took ${data.event} from ${data.sender ?? data.from ?? 'a part'}`
      : 'took a request (its data is cut short in the trace)';
  }
  const kinds = observed.get(step.id);
  const reported = kinds ? ` [${kinds.join(', ')}]` : '';
  const moved = step.exited.length || step.entered.length ? `: ${step.exited.join(',') || '-'} -> ${step.entered.join(',') || '-'}` : '';
  return `${String(step.at).padStart(8)} ms  ${who} ${what}${reported}${moved}`;
}

// The steps that explain run.finding, each with its line: [{ step, text }].
export function explained(run) {
  const observed = new Map();
  for (const o of run.observations) {
    if (!o.cause || o.kind === 'forwarded' || o.kind === 'answered') continue;
    observed.set(o.cause, [...(observed.get(o.cause) ?? []), o.kind]);
  }
  const shown = dependencies(run, run.finding.cause).filter((step) => {
    const actor = run.actors.get(step.actor);
    if (step.event?.name === 'chosen' || step.type === 'operator') return true;
    if (actor?.group === 'verify') return false;       // the chooser, the episode, the boundary monitors
    return step.transitions.length > 0;                 // a step that took no transition did nothing
  });
  return { earlier: Math.max(0, shown.length - LIMIT), steps: shown.slice(-LIMIT).map((step) => ({ step, text: line(step, run, observed) })) };
}

// The lines that explain run.finding.
export function explain(run) {
  const { earlier, steps } = explained(run);
  const lines = steps.map(({ text }) => text);
  if (earlier) lines.unshift(`         (${earlier} earlier steps)`);
  return lines;
}
