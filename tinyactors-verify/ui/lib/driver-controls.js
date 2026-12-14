// Optional shortcuts to a driver's existing event. Bind just the intent
// and a key from its current data. The driver still builds the payload.
export function controls(store, actor, help) {
  if (store.mode !== 'simulation' || !actor || actor.ended != null || store.part(actor.group)?.kind !== 'driver') return [];
  const spec = help.charts?.[actor.chart]?.controls;
  if (!spec?.buttons) return [];
  const vars = actor.variables ?? {};
  const question = [...store.choices.values()].find(q => q.actor === actor.id);
  return spec.buttons.flatMap(rule => {
    const items = vars[rule.items] ?? {};
    const keys = Array.isArray(items) ? items : Object.keys(items);
    return keys.flatMap(key => {
      if (typeof key !== 'string' || (rule.exclude && Object.hasOwn(vars[rule.exclude] ?? {},key))) return [];
      const data = { [spec.parameter]:key };
      // A held driver must answer its actual question instead of bypassing it.
      const offered = question?.options.find(o => o.value?.event === rule.event && o.value?.data?.[spec.parameter] === key);
      if (question && !offered) return [];
      const command = offered ? {name:'choice.answer',args:{id:question.id,value:offered.value}} :
        {name:'driver.send',args:{actor:actor.id,event:rule.event,data}};
      return [{ key, rule, command, label:rule.label+' '+key, actor:actor.id }];
    });
  });
}

// Quick buttons, submitted forms and answers all start the same receipt.
export function taskFor(store, actor, help, {event,data}) {
  const spec = help.charts?.[actor?.chart]?.controls;
  const rule = spec?.buttons?.find(r => r.event === event);
  const key = rule && data?.[spec.parameter];
  if (!key) return null;
  return {actor:actor.id,rule,key,label:rule.label+' '+key,
    since:store.observations.at(-1),before:actor.variables?.[rule.savedIn]?.[key]};
}

export function receipt(store, task) {
  const { actor, key, rule, since } = task;
  const subject = store.actors.get(actor);
  const spec = rule.receipt;
  if (!spec) {
    const saved = subject?.variables?.[rule.savedIn]?.[key];
    return {message:saved && saved !== task.before ? rule.success : 'Waiting for the writer'};
  }
  // Match this attempt and its revision. A previous publication of the
  // same note, even on another device, must not count as a new success.
  const events = store.observations;
  const index = since ? events.indexOf(since) : -1;
  if (since && index < 0) return {message:'Outside retained history'};
  const recent = events.slice(index+1).filter(o => o.key === key);
  const start = recent.find(o => o.actor === actor && o.kind === spec.start);
  const revision = start?.data?.revision;
  if (!revision) return {message:'Waiting for the writer'};
  const after = recent.slice(recent.indexOf(start)+1);
  const matched = after.filter(o => o.data?.revision === revision);
  const record = matched.findLast(o => o.kind === spec.record && typeof o.data.markdown === 'string');
  const outcome = matched.find(o => o.actor === actor && o.kind === spec.end);
  const result = outcome?.data.outcome;
  const stage = spec.stages.find(stage => matched.some(o => o.kind === stage.kind && (!stage.state || o.data.state === stage.state)));
  const pending = store.clock.running ? spec.pending : spec.pending + '. Press Run to continue.';
  const message = [stage?.label || (result ? '' : pending), result && 'Writer reported '+result].filter(Boolean).join(' · ');
  return {message,record};
}
