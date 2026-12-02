import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

export const recipient = 'alex@example.test';

export function compile(source) {
  return compileCharts([{ name: 'outbox.scxml', text: source }], { warningsAsErrors: true });
}

export async function createOutbox(compiled, { clock, deliver, observe = () => {} }) {
  const host = new Host(compiled, {
    system: 'undo-send',
    ...(clock ? { clock } : {}),
    ioProcessors: {
      'urn:undo-send:compose': {
        receive(send) {
          observe('outbox', 'composer', send.event);
        },
      },
      'urn:undo-send:mail': {
        async receive(send) {
          const message = send.data.message;
          observe('outbox', 'inbox', send.event, message);
          try {
            await deliver(message);
          } catch {
            observe('inbox', 'outbox', 'delivery.rejected');
            send.answer('delivery.rejected');
            return;
          }
          observe('inbox', 'outbox', 'delivery.accepted');
          send.answer('delivery.accepted');
        },
      },
    },
  });
  const actor = host.spawn('outbox');
  await host.idle();

  async function handle(event, data) {
    observe('composer', 'outbox', event, data);
    actor.send(event, data);
    await host.idle();
  }

  return {
    send(subject, body) {
      return handle('mail.send', { to: recipient, subject, body });
    },
    undo: () => handle('mail.undo'),
    async state() {
      await host.idle();
      return (await actor.state()).value;
    },
    timeLeft: () => host.nextDeadline ?? 0,
    close: () => host.close(),
  };
}

export async function simulate(compiled) {
  const clock = new SimulatedClock();
  const messages = [];
  const inbox = [];
  const outbox = await createOutbox(compiled, {
    clock,
    deliver(message) {
      inbox.push({ ...message, time: clock.now });
    },
    observe(from, to, event, data) {
      messages.push({ from, to, event, data, time: clock.now });
    },
  });

  // Let the host reach quiescence after the simulated clock fires. Reading
  // state also gives us the same view that the UI's inspector uses.
  return {
    ...outbox,
    async advance(milliseconds) {
      clock.increment(milliseconds);
      await outbox.state();
    },
    async snapshot() {
      const state = await outbox.state();
      return structuredClone({ state, time: clock.now, remaining: outbox.timeLeft(), messages, inbox });
    },
  };
}
