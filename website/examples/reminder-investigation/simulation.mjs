import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

const scheduled = [15120, 'report.scheduled'];
const finished = [15240, 'report.finished'];
export const morning = [scheduled, finished];
export const scenarios = {
  overlap: [scheduled, [15180, 'report.reopened'], finished],
  reopen: [...morning, [36359, 'report.reopened'], [36360, 'report.finished'], [36366, 'report.reopened'], [36367, 'report.finished']],
};
export const restoredTabs = [scenarios.reopen.slice(2, 4), scenarios.reopen.slice(4)];

export function compile(source) {
  return compileCharts([{ name: 'reminders.scxml', text: source }], { warningsAsErrors: true });
}

export async function simulate(compiled, inputs) {
  const clock = new SimulatedClock();
  const notifiedToday = new Set();
  const world = { staff: [], shared: [], report: [], runs: [] };
  const host = new Host(compiled, {
    system: 'reminder-investigation',
    clock,
    ioProcessors: {
      'urn:reminders:report': {
        receive(send) {
          const time = clock.now / 1000;
          if (send.event === 'report.started') {
            world.runs.push({ origin: send.data.origin, start: time, finish: null, delivery: {} });
          } else if (send.event === 'report.completed') {
            world.runs.at(-1).finish = time;
            return;
          }
          world.report.push({
            time,
            action: send.event === 'report.blocked' ? 'blocked' : send.data.origin,
          });
        },
      },
      'urn:reminders:mail': {
        receive(send) {
          const { recipient, staffID } = send.data;
          const alreadySent = Boolean(staffID && notifiedToday.has(staffID));
          world.runs.at(-1).delivery[recipient] = { staffRecord: Boolean(staffID), alreadySent };
          if (alreadySent) {
            world.report.push({ time: clock.now / 1000, action: 'staff-skipped' });
            return;
          }
          if (staffID) notifiedToday.add(staffID);
          world[recipient].push(clock.now / 1000);
        },
      },
    },
  });
  const snapshots = [];
  try {
    const actor = host.spawn('reminders');
    await host.idle();
    for (const [seconds, event] of inputs) {
      clock.increment(seconds * 1000 - clock.now);
      actor.send(event);
      await host.idle();
      snapshots.push(structuredClone(world));
    }
    return snapshots;
  } finally {
    host.close();
  }
}
