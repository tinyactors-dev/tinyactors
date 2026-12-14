// One invocation per decision, one seeded chooser actor for the episode.
// Never use the chart's invokeid as a correlation key: it can be reused
// immediately on re-entry, while a previous answer is still in flight.
export class ChooserService {
  pending = new Map();
  serial = 0;

  start(invocation, options, question) {
    if (!Array.isArray(options) || !options.length || options.some(({value}) =>
      !(typeof value === 'string' ? value : typeof value?.event === 'string' && value.event))) {
      throw new Error('verify:chooser needs at least one named event option');
    }
    const {host,session,traceparent} = invocation;
    const token = 'decision-' + ++this.serial;
    const asker = host.actor(session).address.text;
    const chooser = host.actor('chooser');
    this.pending.set(token, invocation);
    chooser.send('choose', {token,asker,question,options}, {traceparent});
    return {
      stop: () => {
        if (this.pending.delete(token)) chooser.send('withdraw', {token});
      },
    };
  }

  receive({data:{token,value},traceparent}) {
    const invocation = this.pending.get(token);
    this.pending.delete(token);
    if (!invocation?.running) return;
    const {event,data} = typeof value === 'string' ? {event:value} : value;
    invocation.sendBack(event, data === undefined ? {} : data, {traceparent});
  }
}
