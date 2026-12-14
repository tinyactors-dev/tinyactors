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
  const waiting = spec?.waiting || rule.waiting || 'Waiting for an update';
  if (!spec) {
    if (!rule.savedIn) return {message:rule.success || 'Sent'};
    const saved = subject?.variables?.[rule.savedIn]?.[key];
    return {message:saved !== undefined && saved !== task.before ? rule.success || 'Saved' : waiting};
  }
  // Scope a receipt to this attempt. Earlier attempts, overlapping keys and
  // a different driver's operation must not satisfy this receipt.
  const events = store.observations;
  const index = since ? events.indexOf(since) : -1;
  if (since && index < 0) return {message:'Outside retained history'};
  const recent = events.slice(index+1).filter(o => o.key === key);
  const start = recent.find(o => o.actor === actor && o.kind === spec.start);
  const id = start?.data?.[spec.match];
  if (!start || (spec.match && id == null)) return {message:waiting};
  const matched = recent.slice(recent.indexOf(start)+1).filter(o => !spec.match || o.data?.[spec.match] === id);
  const display = spec.record;
  const record = display && matched.findLast(o => o.kind === display.kind &&
    (!display.field || o.data?.[display.field] !== undefined));
  const end = matched.find(o => o.actor === actor && o.kind === spec.end);
  const result = end?.data?.[spec.result];
  const stage = spec.stages?.find(stage => matched.some(o => o.kind === stage.kind &&
    Object.entries(stage.where ?? {}).every(([k,v]) => o.data?.[k] === v)));
  const pending = (spec.pending || waiting) + (store.clock.running ? '' : '. Press Run to continue.');
  const report = result != null ? (spec.reported || 'Result')+' '+result : '';
  return {message:[stage?.label || (!report && pending),report].filter(Boolean).join(' · '),record};
}
