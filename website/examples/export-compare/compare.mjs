import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

export const revocation = 'access.revoked';
export const completion = 'retry.finished';
export const failure = 'export.failed';

export function compile(text) {
  return compileCharts([{ name: 'export.scxml', text }]);
}

export async function run(compiled, events, cancelOnRevocation) {
  const clock = new SimulatedClock();
  const requests = [];
  const queue = [];
  let hasAccess = true;
  let outcome = 'pending';
  const host = new Host(compiled, {
    system: 'export-demo',
    clock,
    ioProcessors: {
      'urn:export-queue': {
        receive(send) {
          if (send.event === 'retry.enqueue') queue.push({ name: 'Customer list export', attempt: 2 });
          if (send.event === 'retry.cancel') queue.shift();
        },
      },
      'urn:export-email': {
        receive(send) {
          requests.push({ event: send.event, hasAccess, time: clock.now });
        },
      },
    },
    onDone(_actor, data) {
      outcome = data.outcome;
    },
  });
  try {
    const actor = host.spawn('export', { params: { cancelOnRevocation } });
    await host.idle();
    for (const event of events) {
      clock.increment(100);
      if (event === revocation) hasAccess = false;
      if (outcome !== 'pending') continue;
      if (event === completion && !queue.shift()) continue;
      actor.send(event);
      await host.idle();
    }
    return { outcome, requests, queue, hasAccess };
  } finally {
    host.close();
  }
}

export function compare(compiled, revocationFirst) {
  const events = revocationFirst
    ? [failure, revocation, completion]
    : [failure, completion, revocation];
  return Promise.all([run(compiled, events, false), run(compiled, events, true)]);
}

export function onlySendsWithAccess(result) {
  return result.requests.every(request => request.hasAccess);
}

export function sequences(length) {
  if (length === 0) return [[]];
  return sequences(length - 1).flatMap(events =>
    [failure, revocation, completion].map(event => [...events, event]));
}
