import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

/** The chart runs against a socket that holds each open request until it gets a reply. */
export function createLab(source) {
  const clock = new SimulatedClock();
  const compiled = compileCharts([{ name: 'connection.scxml', text: source }]);
  const messages = [];
  let pending;
  let latestEvent;
  let attempt = 0;
  let host;
  try {
    host = new Host(compiled, {
      system: 'lab',
      clock,
      ioProcessors: {
        'urn:socket': {
          receive(send) {
            pending = { sender: send.sender, attempt: ++attempt };
            record('Chart → Socket', 'Open connection');
          },
        },
      },
    });
  } finally {
    compiled.close();
  }
  const actor = host.spawn('connection');
  const record = (route, message) => messages.push({ at: clock.now, route, message });

  return {
    async read() {
      await host.idle();
      const { value } = await actor.state();
      const { timers } = await host.actorGet({ session: actor });
      return { now: clock.now, value, timers, pending: pending?.attempt, latestEvent, messages: messages.slice(-6) };
    },
    drop() {
      latestEvent = 'socket.closed';
      record('Socket → Chart', 'Connection dropped');
      actor.send(latestEvent);
    },
    async advance(timer) {
      latestEvent = timer.event;
      clock.increment(timer.due - clock.now);
      record('Clock', 'Advanced to the next timer');
      await host.idle();
      if (pending && (await actor.state()).value === 'offline') {
        pending = undefined;
        record('Socket', 'Open request expired');
      }
    },
    reply(opened) {
      latestEvent = opened ? 'socket.opened' : 'socket.failed';
      record('Socket → Chart', opened ? 'Connection opened' : 'Attempt failed');
      pending.sender.send(latestEvent);
      pending = undefined;
    },
    close() { host.close(); },
  };
}
