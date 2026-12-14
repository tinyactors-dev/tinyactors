// The relay: the one I/O processor of Verify's host. It decides nothing.
//
// A send of a wrapped type from any actor becomes `link.request`
// `{ id, from, sender, type, event, data }` (from: the sender's part,
// sender: its name, when it has one) for the link actor of that connection,
// continuing the send's trace, and the send stays open (its handler returns
// a promise). The link answers with `<send type="relay" event="link.answer">`
// `{ id, event, data }` or `link.fail` `{ id }`: the first answer is
// `send.answer()` continuing the link's step's trace, so the answer's cause
// is the link's step; a later one with the same id is delivered again (a
// duplicate); a failure is `send.fail()`.
//
// What the runtime reports (observations, findings) goes to the episode
// actor, between charts; the server reads it from the episode's steps.
//
// Drive mode: a request on a driven link (the world file's <drive>) goes
// to the link as above, the shadow, and to the live system (`perform`,
// src/drive.mjs). The requester hears the live system's answer, reported
// as a `real` observation; the link's answer is not delivered but
// reported as `predicted`, each { key: <link> <id>, link, id, type,
// request, answer, data }, for the `shadow` monitor.

const SETTLED = Promise.resolve();
export const RELAY_TYPE = 'relay';

export class Relay {
  // route(from, type, sender) → { actor, host } or undefined; partOf(session) → a
  // part's name; nameOf(session) → the actor's name, or undefined;
  // relayed(traceparent, { event, type, target }) records where a step's send went;
  // notice(text) for the log.
  // failed(sendTraceparent, sender, linkTraceparent): the link's step failed the send.
  // driven(link) whether a link is driven; perform(link, event, data) the
  // live system's answer, a promise of { event, data }; observe(data,
  // traceparent) an observation for the episode; deliver(fn) runs fn in
  // its own turn of the hosts.
  constructor({ route, partOf, nameOf, relayed, failed, notice, driven = () => false, perform, observe, deliver }) {
    Object.assign(this, { route, partOf, nameOf, relayed, failed, notice, driven, perform, observe, deliver });
    this.requests = new Map();
    this.next = 0;
  }

  receive(send) {
    if (send.type === RELAY_TYPE) return this.fromLink(send);
    const from = this.partOf(send.session);
    const sender = this.nameOf(send.session) ?? send.sender ?? null;
    const link = this.route(from, send.type, sender);
    if (!link) {
      send.fail();
      return undefined;
    }
    const id = `r${++this.next}`;
    this.requests.set(id, { send, sender: send.session, sendid: send.sendid, traceparent: send.traceparent, answered: false });
    this.relayed(send.traceparent, { data:send.data, event: send.event, type: send.type, target: String(link.actor) });
    const options = send.traceparent ? { traceparent: send.traceparent } : undefined;
    link.host.send(link.actor, 'link.request', { id, from, sender, type: send.type, event: send.event, data: send.data ?? null }, options);
    if (this.driven(link.id)) this.toLive(this.requests.get(id), { id, link: link.id, type: send.type, request: send.event });
    // A promise keeps the send open past its batch: the link answers later.
    return SETTLED;
  }

  // A host closed (an application restarted): what its actors asked is
  // forgotten, so a later answer reaches nobody.
  forget(host) {
    for (const request of this.requests.values()) {
      if (request.send.host === host) Object.assign(request, { answered: true, forgotten: true });
    }
  }

  // A driven request made of the live system: its answer is the requester's.
  toLive(request, about) {
    request.driven = about;
    const real = (answer, extra = {}) => this.observe({ kind: 'real', key: `${about.link} ${about.id}`, ...about, ...answer, ...extra }, request.traceparent);
    this.perform(about.link, request.send.event, request.send.data ?? null).then(
      ({ event, data }) => this.deliver(() => {
        if (!request.answered && !request.forgotten) request.send.answer(event, data ?? undefined);
        request.answered = true;
        real({ answer: event, data: data ?? null });
      }),
      (error) => this.deliver(() => {
        if (!request.answered && !request.forgotten) request.send.fail();
        request.answered = true;
        real({ answer: 'error.communication', data: null }, { reason: String(error?.message ?? error) });
      }),
    );
  }

  fromLink(send) {
    const data = send.data ?? {};
    const request = this.requests.get(String(data.id));
    if ((send.event === 'link.answer' || send.event === 'link.fail') && request?.driven) {
      // the shadow's answer: a prediction, which nobody hears (its first only)
      if (!request.predicted) {
        request.predicted = true;
        const answer = send.event === 'link.answer' ? { answer: data.event, data: data.data ?? null } : { answer: 'error.communication', data: null };
        this.observe({ kind: 'predicted', key: `${request.driven.link} ${request.driven.id}`, ...request.driven, ...answer }, send.traceparent);
      }
      return;
    }
    if ((send.event === 'link.answer' || send.event === 'link.fail') && request) {
      const options = send.traceparent ? { traceparent: send.traceparent } : undefined;
      if (send.event === 'link.answer') {
        this.relayed(send.traceparent, { data:send.data, event: send.event, type: RELAY_TYPE, target: String(request.sender) });
        if (!request.answered) request.send.answer(data.event, data.data ?? undefined, options);
        else if (!request.forgotten) request.send.host.send(request.sender, data.event, data.data ?? undefined, { ...options, ...(request.sendid ? { sendid: request.sendid } : {}) });
      } else if (!request.answered) {
        // send.fail() takes no trace context, so the core parents the
        // sender's error.communication under the sender's own send: tell
        // the trace that the link's step caused it.
        this.relayed(send.traceparent, { data:send.data, event: send.event, type: RELAY_TYPE, target: String(request.sender) });
        this.failed(request.traceparent, String(request.sender), send.traceparent);
        request.send.fail();
      }
      request.answered = true;
      return;
    }
    // Progress before the answer (an upload's pieces): an event under the
    // request's sendid, the request still open, as a processor that streams does.
    if (send.event === 'link.progress' && request) {
      if (!request.forgotten && !request.answered) {
        const options = send.traceparent ? { traceparent: send.traceparent } : {};
        request.send.host.send(request.sender, data.event, data.data ?? undefined, { ...options, ...(request.sendid ? { sendid: request.sendid } : {}) });
      }
      return;
    }
    if (send.event === 'link.answer' || send.event === 'link.fail' || send.event === 'link.progress') return; // an answer to a request no longer open
    this.notice(`actor ${send.session} sent ${send.event} to the relay, which takes link.answer, link.progress and link.fail`);
    send.fail();
  }
}
