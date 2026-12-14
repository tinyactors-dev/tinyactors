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

// A finding as a story a person reads: what the monitor judged, the
// exchanges between the product's parts, the faults that bent them, and the
// application step that drew the wrong conclusion. Verify's machinery (the
// links, the chooser, the episode, the monitors) is folded into the items it
// affected: a link's request and answer are one exchange, its chooser's
// answers marks on it.
//
// run: { steps, actors, observations ({ kind, key, cause, at, actor, data }),
// finding: { cause, actor, key }, kinds: Map group -> part kind, changed:
// Map step id -> { variable: { before, after } } }.
export function story(given) {
  const run = { ...given, changed: changes(given) };
  const path = dependencies(run, run.finding.cause);
  const byID = new Map(run.steps.map((step) => [step.id, step]));
  const kindOf = (id) => {
    const actor = run.actors.get(id);
    if (!actor) return undefined;
    if (actor.group === 'verify') return 'verify';
    if (actor.name?.startsWith('link:')) return 'link';
    return run.kinds?.get(actor.group) ?? 'application';
  };
  const product = (id) => ['application', 'processor', 'driver'].includes(kindOf(id));
  // a world processor's helper: an actor it spawned per request (the gateway's exchange), which stands for the
  // processor's own code; its steps are told in the request it serves, never as rows of their own
  const helper = (id) => helped.has(id);
  const helped = new Set(); // filled from the spawners' `spawned` below
  const helperOf = new Map(); // helper actor -> the far end's step that spawned it
  const choice = (step) => {
    const { question, value, ref } = step.event?.data ?? {};
    const options = byID.get(step.cause)?.event?.data?.options ?? [];
    const fault = options.length > 0 && JSON.stringify(value) !== JSON.stringify(options[0].value);
    return { question, value, ref, fault };
  };
  // the step before s by cause. Two have none in the trace: a spawned child's first step (its parent's step
  // that spawned it is) and a spawner's `actor.done` (the child's last step before it is)
  const lastOf = (actor, at) => run.steps.filter((t) => t.actor === actor && t.at <= at).at(-1);
  // A spawner's child (the gateway's exchange per request) has no parent in the trace either: the spawner's
  // `spawned` names it, and the spawner's step before that is the request it serves.
  const spawnedBy = new Map();
  run.steps.forEach((t, i) => {
    const child = t.event?.name === 'spawned' && /#_scxml_(\d+)$/.exec(t.event.data?.address ?? '')?.[1];
    if (!child) return;
    for (let j = i - 1; j >= 0; j--) if (run.steps[j].actor === t.actor && run.steps[j].event?.name !== 'spawned' && run.steps[j].event?.name !== 'actor.done') { spawnedBy.set(child, run.steps[j]); break; }
  });
  const before = (s) => {
    if (s.cause) return byID.get(s.cause);
    if (!s.event && spawnedBy.has(s.actor)) return spawnedBy.get(s.actor);
    if (!s.event && run.actors.get(s.actor)?.parent) return lastOf(run.actors.get(s.actor).parent, s.at);
    const session = /#_scxml_(\d+)$/.exec(s.event?.data?.address ?? '')?.[1];
    return session && lastOf(session, s.at);
  };

  // the facts the monitor judged: its observations of the finding's key that took a transition, the latest of each
  // kind; the headline is the latest and the one it contradicts (what a person was told, when they were)
  const facts = new Map();
  for (const step of path) {
    if (step.actor !== run.finding.actor || !step.event || !step.transitions.length) continue;
    const { kind, key, source, _targets, ...data } = step.event.data ?? {};
    if (kind !== step.event.name) continue;  // exclude the monitor's own timers
    // of the finding's key, or naming it; the one that broke the promise in any case
    if (step.id !== run.finding.cause && key !== run.finding.key && !JSON.stringify(data).includes(JSON.stringify(run.finding.key))) continue;
    const reported = byID.get(byID.get(step.cause)?.cause);
    facts.delete(kind);
    facts.set(kind, { kind, key, at: step.at, data, ...(reported ? { actor: reported.actor, step: reported.id, told: kindOf(reported.actor) === 'driver' } : {}) });
  }
  const list = [...facts.values()];
  const trigger = list.at(-1);
  const earlier = list.slice(0, -1).reverse();
  const against = earlier.find((f) => f.told && !trigger?.told) ?? earlier.find((f) => f.kind !== trigger?.kind);
  const headline = [against, trigger].filter(Boolean);

  // what the story tells: the steps the facts follow from by cause, and an application actor's earlier steps (its
  // state is what it decided from); a person's or a world part's earlier steps only where they caused one of those
  const previous = new Map(); const last = new Map();
  for (const step of run.steps) { if (last.has(step.actor)) previous.set(step.id, last.get(step.actor)); last.set(step.actor, step.id); }
  const tells = new Set();
  const stack = [run.finding.cause, ...headline.map((f) => f.step)];
  while (stack.length) {
    const s = byID.get(stack.pop());
    if (!s || tells.has(s.id)) continue;
    tells.add(s.id);
    const up = before(s);
    const application = kindOf(s.actor) === 'application';
    // a send to itself (a person's timer) is its own history: followed, like its previous step, only for an application
    if (up && (up.actor !== s.actor || application)) stack.push(up.id);
    if (application) stack.push(previous.get(s.id));
  }
  const told = run.steps.filter((s) => tells.has(s.id));

  // exchanges: a link's request, the far end's step that took it, the requester's step that took the answer (or
  // its failure), the chooser's answers that bent it, and the exchanges the answer started in turn
  const exchanges = new Map();
  const byRequest = new Map(); // requester step id -> [exchange id]
  const answers = new Map();   // answer step id -> exchange
  const fars = new Map();      // far end's step id -> exchange
  for (const step of run.steps) {
    if (kindOf(step.actor) !== 'link' || step.event?.name !== 'link.request' || !tells.has(step.cause)) continue;
    const request = step.event.data;
    const sender = byID.get(step.cause);
    if (!sender || typeof request !== 'object' || request === null) continue;
    const link = run.actors.get(step.actor).name.slice(5);
    const mine = (o) => o.data?.link === link && o.data?.id === request.id;
    const answered = run.observations.find((o) => o.kind === 'answered' && mine(o));
    const refused = run.observations.find((o) => o.kind === 'refused' && mine(o));
    const ofLink = new Set(run.steps.filter((s) => s.actor === step.actor && (s.event?.data?.id === request.id || s.event?.data?.ref === request.id)).map((s) => s.id));
    ofLink.add(step.id);
    const far = run.steps.find((s) => ofLink.has(s.cause) && s.actor !== step.actor && product(s.actor));
    // the far end's code done by a helper it spawned: the helper's steps belong to this request, and what the helper
    // asked of an application is what the request did there
    // (a spawner's `spawned` names the child: the far end's next step that took one, after this request)
    const spawned = far && run.steps.find((t) => t.actor === far.actor && t.event?.name === 'spawned' && run.steps.indexOf(t) > run.steps.indexOf(far));
    const served = spawned && /#_scxml_(\d+)$/.exec(spawned.event.data?.address ?? '')?.[1];
    const helperSteps = served ? run.steps.filter((t) => t.actor === served) : [];
    const back = answered ?? refused;
    const answer = (back && run.steps.find((s) => s.cause === back.cause && s.actor === sender.actor))
      || run.steps.find((s) => ofLink.has(s.cause) && s.actor === sender.actor && s.event?.name === 'error.communication');
    const faults = run.steps.filter((s) => s.actor === step.actor && s.event?.name === 'chosen' && s.event.data?.ref === request.id).map(choice).filter((c) => c.fault).map((c) => c.value);
    const exchange = {
      id: `${link} ${request.id}`, link, from: sender.actor, ...(far ? { to: far.actor } : {}),
      request: { step: sender.id, event: request.event, ...(request.data !== undefined && request.data !== null ? { data: request.data } : {}), at: step.at },
      ...(far ? { delivered: { step: far.id, at: far.at, ...(run.changed?.has(far.id) ? { changed: run.changed.get(far.id) } : {}) } } : {}),
      ...(answer ? { answer: { step: answer.id, at: answer.at, ...stepFields(answer, run) } } : {}),
      ...(refused || answer?.event?.name === 'error.communication' ? { failed: true } : {}),
      ...(faults.length ? { faults } : {}),
      ...(served ? { helper: served } : {}),
      steps: [...ofLink, ...(far ? [far.id] : []), ...helperSteps.map((t) => t.id), ...(answer ? [answer.id] : [])],
    };
    exchanges.set(exchange.id, exchange);
    byRequest.set(sender.id, [...(byRequest.get(sender.id) ?? []), exchange.id]);
    if (answer) answers.set(answer.id, exchange);
    if (far && kindOf(far.actor) !== 'application') fars.set(far.id, exchange);
    if (served) helped.add(served);
    for (const t of helperSteps) { fars.set(t.id, exchange); helperOf.set(t.id, exchange); }
  }
  // what a helper's steps caused in an application (a direct send, no link): the request's effects there
  for (const e of exchanges.values()) {
    if (!e.helper) continue;
    const ids = new Set(e.steps);
    const effects = run.steps.filter((t) => ids.has(t.cause) && kindOf(t.actor) === 'application' && tells.has(t.id));
    if (effects.length) e.effects = effects.map((t) => ({ step: t.id, actor: t.actor, at: t.at, event: t.event?.name }));
    // the helper's own link requests (pieces to the blob store) are part of the exchange
    for (const t of e.steps) for (const id of byRequest.get(t) ?? []) { const n = exchanges.get(id); if (n) n.within = e.id; }
  }
  const loud = (e) => !!(e.faults || e.failed);
  // a request worth an item: one answered, failed or bent, or one to an application; the rest are quiet marks on the item that sent them
  const worth = (e) => e.answer || loud(e) || kindOf(e.to) === 'application';
  for (const e of exchanges.values()) {
    const next = e.answer && (byRequest.get(e.answer.step) ?? []).map((id) => exchanges.get(id));
    if (next?.length) { e.then = next.filter(worth).map((n) => n.id); const quiet = next.filter((n) => !worth(n)).map((n) => n.id); if (quiet.length) e.quiet = quiet; if (!e.then.length) delete e.then; }
  }

  // rows: a product step that did something, a person's choice, a fault of the weather, an operator's action;
  // an exchange's answer is part of its item, and an `arrival` row of its own when it came at a later moment
  const rows = [];
  const rowOf = new Map(); // step id -> the row whose item tells it
  const fold = (row, e) => { for (const id of [e.request.step, e.delivered?.step, e.answer?.step].filter(Boolean)) if (!rowOf.has(id)) rowOf.set(id, row); for (const n of e.then ?? []) fold(row, exchanges.get(n)); };
  for (const step of run.steps) {
    if (step.type === 'operator') { rows.push({ type: 'operator', at: step.at, step: step.id, action: step.action, application: step.application, ...(step.from !== undefined ? { from: step.from } : {}) }); continue; }
    const kind = kindOf(step.actor);
    const decided = step.event?.name === 'chosen' && choice(step).fault; // a choice that is not its simplest
    if (kind === 'verify') {
      const weather = decided && /^weather (\S+)/.exec(choice(step).question ?? '');
      if (weather) rows.push({ type: 'fault', at: step.at, step: step.id, link: weather[1], value: choice(step).value });
      continue;
    }
    if (!product(step.actor)) continue;
    if (kind === 'driver' && step.event) {
      const origin = byID.get(step.cause);
      const question = origin?.event?.data;
      if (origin?.chart === 'chooser' && question?.token) {
        const value = {event: step.event.name, data: step.event.data ?? {}};
        const first = question.options?.[0]?.value;
        if (first !== value.event && JSON.stringify(first) !== JSON.stringify(value)) {
          rows.push({ type: 'act', at: step.at, step: step.id, actor: step.actor, choice: value });
        }
        continue;
      }
    }
    if (!tells.has(step.id) && !fars.has(step.id)) continue;
    // the far end taking a request, or the requester taking its answer: told in the exchange's item, and an
    // arrival of its own when it came at a later moment
    const exchange = answers.get(step.id) ?? fars.get(step.id);
    const item = exchange && rowOf.get(exchange.request.step);
    if (item) {
      if (step.at > item.at) rows.push({ type: 'arrival', at: step.at, step: step.id, actor: step.actor, exchange: exchange.id, ...(fars.get(step.id) === exchange ? { delivery: true } : {}) });
      continue;
    }
    if (fars.has(step.id)) continue;
    if (helper(step.actor)) continue; // a helper's step outside any request it serves is still the processor's code
    const started = (byRequest.get(step.id) ?? []).map((id) => exchanges.get(id));
    if (!step.event && !started.some(worth)) continue; // an actor starting is news only when it asks something
    // a person's own doings (a timer, checking state) are their life, not the story: what the product told them is
    if (kind === 'driver' && step.cause && kindOf(byID.get(step.cause)?.actor) !== 'application') continue;
    if (!step.transitions.length && !started.some(worth)) continue;
    // a world part serving as it always does (a piece stored, a fact read) is context, not a row: one that changed state is
    const moved = step.transitions.some((t) => t.targets.length && !t.targets.includes(t.source));
    if (kind === 'processor' && !moved && !started.some(worth)) continue;
    // a step its own part caused in the same moment is part of that step's item
    const parent = rowOf.get(step.cause);
    const row = { type: 'step', at: step.at, step: step.id, actor: step.actor, ...stepFields(step, run),
      ...(parent && parent.at === step.at && run.actors.get(parent.actor)?.group === run.actors.get(step.actor)?.group ? { within: parent.within ?? parent.step } : {}),
      ...(started.some(worth) ? { exchanges: started.filter(worth).map((e) => e.id) } : {}),
      ...(started.some((e) => !worth(e)) ? { quiet: started.filter((e) => !worth(e)).map((e) => e.id) } : {}) };
    rows.push(row);
    rowOf.set(step.id, row);
    for (const e of started) fold(row, e);
  }

  const entity = run.storySpec?.entity;
  const entities = storyEntities(run.observations, entity);

  // the decisive step: the application step that decided what the person was told (else what the monitor judged last)
  // (a person's own action leads back to no application step: then the other fact's)
  // first, the value the contradiction turns on (in the last fact, not in the one it contradicts): the last
  // application step on the story that wrote it decided it
  const leaves = (v, out = new Set()) => { if (typeof v === 'string' && v.length > 3) out.add(v); else if (v && typeof v === 'object') for (const x of Object.values(v)) leaves(x, out); return out; };
  const theirs = leaves(against?.data ?? {});
  // Long hex identifiers distinguish values that a shared label cannot.
  const wrong = [...leaves(trigger?.data ?? {})].filter((v) => !theirs.has(v) && /^[0-9a-f]{12,}$/i.test(v) && !entities[v]?.[entity?.source]);
  // the first step that made it without being given it: where data was read, a variable it changed to it; else the first request an application step sent
  // that carried it (a step's sends say what it computed, and the trace keeps them where it reads no data)
  const carries = (v) => wrong.some((w) => JSON.stringify(v ?? null).includes(w));
  const onStory = run.steps.filter((s) => tells.has(s.id) && kindOf(s.actor) === 'application' && s.at <= (trigger?.at ?? Infinity));
  let decisive = wrong.length ? (onStory.filter((s) => !carries(s.event?.data) && Object.values(run.changed?.get(s.id) ?? {}).some((c) => carries(c.after) && !carries(c.before))).at(0)
    ?? onStory.find((s) => !carries(s.event?.data) && [...exchanges.values()].some((e) => e.request.step === s.id && carries(e.request.data)))) : undefined;
  for (const fact of decisive ? [] : [...headline.filter((f) => f.told), trigger, ...earlier]) {
    for (let s = fact && byID.get(fact.step); s && !decisive; s = before(s)) {
      if (kindOf(s.actor) === 'application' && s.transitions.length) decisive = s;
    }
    if (decisive) break;
  }

  const used = new Set();
  const use = (id) => { const e = exchanges.get(id); if (!e || used.has(id)) return; used.add(id); for (const n of [...(e.then ?? []), ...(e.quiet ?? [])]) use(n); };
  for (const r of rows) for (const id of [...(r.exchanges ?? []), ...(r.quiet ?? []), ...(r.exchange ? [r.exchange] : [])]) use(id);
  const shown = [...exchanges.values()].filter((e) => used.has(e.id));
  const actors = [...new Set([...rows.map((r) => r.actor), ...shown.flatMap((e) => [e.from, e.to])].filter((id) => id && product(id)))];
  return {
    facts: headline,
    participants: actors.map((id) => ({ actor: id, name: run.actors.get(id)?.name, group: run.actors.get(id)?.group, kind: kindOf(id) })),
    exchanges: shown,
    rows,
    ...(decisive ? { decisive: { step: decisive.id, actor: decisive.actor, at: decisive.at, ...stepFields(decisive, run) } } : {}),
    entities,
  };
}

// A world may associate an identifier with the source that produced it.
// A derived identifier can share content with a known source. Compare
// content locally and return the attribution, never another copy of it.
export function storyEntities(observations, spec) {
  const entities = new Map(), stored = new Map();
  if (!spec) return {};
  const {id, source, members, memberID, compare, match} = spec;
  for (const {kind,key,at,data} of observations) {
    const value = data?.[id];
    if (typeof value !== 'string') continue;
    if (kind === spec.origin && !entities.has(value)) {
      const entity = {kind:id,key,at,[source]:data[source]};
      if (members) {
        const parts = Object.entries(data[members] ?? {}).map(([k,v]) => [k,v?.[memberID]]).filter(([,v]) => v != null);
        if (parts.length) entity[members] = Object.fromEntries(parts);
      }
      entities.set(value,entity);
    }
    if (kind === spec.stored && typeof data[compare] === 'string' && !stored.has(value)) {
      stored.set(value,{key,at,content:data[compare]});
    }
  }
  const sources = new Map();
  for (const [value,e] of entities) {
    const content = stored.get(value)?.content;
    if (content !== undefined && e[source] && !sources.has(content)) sources.set(content,e[source]);
  }
  for (const [value,{key,at,content}] of stored) {
    if (entities.has(value)) continue;
    const origin = sources.get(content);
    entities.set(value,{kind:id,key,at,...(origin && match ? {[match]:origin} : {})});
  }
  return Object.fromEntries(entities);
}

// What each step changed: the trace's assignments (`step.assigned`), each against the value the actor's earlier
// steps assigned (`before` absent when no earlier step did), and where the trace has none for a variable, the
// server's data reads (run.changed, a settle's change put on the actor's last step of it).
function changes(run) {
  const out = new Map();
  const known = new Map(); // actor -> Map variable -> value
  const traced = new Set(); // `${actor} ${at} ${variable}` the trace accounted for
  for (const step of run.steps) {
    if (!step.assigned) continue;
    const values = known.get(step.actor) ?? new Map();
    known.set(step.actor, values);
    for (const [k, after] of Object.entries(step.assigned)) {
      traced.add(`${step.actor} ${step.at} ${k}`);
      const had = values.has(k);
      if (had && JSON.stringify(values.get(k)) === JSON.stringify(after)) continue;
      const c = out.get(step.id) ?? {};
      c[k] = had ? { before: values.get(k), after } : { after };
      out.set(step.id, c);
      values.set(k, after);
    }
  }
  const byID = new Map(run.steps.map((step) => [step.id, step]));
  for (const [id, read] of run.changed ?? []) {
    const step = byID.get(id);
    for (const [k, c] of Object.entries(read)) {
      if (step && traced.has(`${step.actor} ${step.at} ${k}`)) continue;
      out.set(id, { ...out.get(id), [k]: c });
    }
  }
  return out;
}

// What a step took and did, for a row: its event and data, transitions, states and the variables it changed.
function stepFields(step, run) {
  return {
    chart: step.chart, event: step.event?.name, ...(step.event?.data !== undefined ? { data: step.event.data } : {}),
    transitions: step.transitions, exited: step.exited, entered: step.entered,
    ...(run.changed?.has(step.id) ? { changed: run.changed.get(step.id) } : {}),
  };
}

// The lines that explain run.finding.
export function explain(run) {
  const { earlier, steps } = explained(run);
  const lines = steps.map(({ text }) => text);
  if (earlier) lines.unshift(`         (${earlier} earlier steps)`);
  return lines;
}
