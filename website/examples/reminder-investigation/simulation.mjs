import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

const minute = 60_000;
const day = 24 * 60 * minute;
export const monitor = '/monitor';
export const report = '/monitor/report';
export const rerun = '/monitor/report?run=again';

export function compile(source, propertySource) {
  return compileCharts([
    { name: 'reminders.scxml', text: source },
    { name: 'reminder-property.scxml', text: propertySource },
  ], { warningsAsErrors: true });
}

export async function createWorld(compiled) {
  const clock = new SimulatedClock();
  clock.increment((4 * 60 + 11) * minute);
  const state = {
    browser: { open: true, path: monitor },
    nextSchedule: clock.now + minute,
    job: null,
    runs: [],
    notices: { staff: [], shared: [] },
    sent: { staff: null },
    activity: [],
    property: { status: 'waiting' },
  };

  function record(service, message) {
    state.activity.push({ time: clock.now, service, message });
  }

  const host = new Host(compiled, {
    system: 'reminder-investigation',
    clock,
    ioProcessors: {
      'urn:reminders:report': {
        receive(send) {
          switch (send.event) {
            case 'report.started': {
              const run = { id: state.runs.length + 1, origin: send.data.origin, start: clock.now, finish: null };
              state.runs.push(run);
              state.job = { run: run.id, due: clock.now + 2 * minute };
              record('Monitor', `Run #${run.id} started (${run.origin}).`);
              break;
            }
            case 'report.blocked':
              record('Monitor', `Request skipped. Run #${state.job.run} is still in progress.`);
              break;
            case 'report.completed': {
              const run = state.runs.at(-1);
              run.finish = clock.now;
              state.job = null;
              record('Monitor', `Run #${run.id} finished.`);
              break;
            }
          }
        },
      },
      'urn:reminders:mail': {
        receive(send) {
          const { recipient, staffID } = send.data;
          const address = recipient === 'staff' ? 'Staff' : 'Support Staff';
          if (staffID && state.sent.staff === Math.floor(clock.now / day)) {
            record('Recipients', `${address} already received a reminder today.`);
            return;
          }
          record('Recipients', staffID ? `${address} has no reminder today.` : `${address} has no staff record.`);
          if (staffID) state.sent.staff = Math.floor(clock.now / day);
          const run = state.runs.at(-1).id;
          state.notices[recipient].push({ time: clock.now, run });
          record('Mail', `Delivered a reminder to ${address} from run #${run}.`);
          property.send('notice.delivered', { recipient: address, day: Math.floor(clock.now / day), run });
        },
      },
      'urn:reminders:property': {
        receive(send) {
          if (send.event === 'property.holding') {
            state.property = { status: 'holding' };
            return;
          }
          const { recipient, run } = send.data;
          state.property = { status: 'failed', recipient, run, time: clock.now };
          record('Property check', `${recipient} received a second reminder today from run #${run}.`);
        },
      },
    },
  });
  const property = host.spawn('reminder-property');
  const actor = host.spawn('reminders');

  async function send(event) {
    actor.send(event);
    await host.idle();
  }

  async function request(path) {
    state.browser.path = path;
    record('HTTP', `GET ${path}`);
    if (path === rerun) await send('report.reopened');
  }

  async function advance(minutes) {
    const until = clock.now + minutes * minute;
    for (;;) {
      const finish = state.job?.due ?? Infinity;
      const next = Math.min(finish, state.nextSchedule);
      if (next > until) break;
      clock.increment(next - clock.now);
      if (finish === next) await send('report.finished');
      if (state.nextSchedule === next) {
        state.nextSchedule += day;
        record('Scheduler', 'Daily report due.');
        await send('report.scheduled');
      }
    }
    clock.increment(until - clock.now);
  }

  await host.idle();
  await request(monitor);
  return {
    snapshot: () => structuredClone({ ...state, time: clock.now }),
    navigate: path => state.browser.open && request(path),
    closeBrowser() {
      state.browser.open = false;
    },
    async openBrowser() {
      if (state.browser.open) return;
      state.browser.open = true;
      await request(state.browser.path);
    },
    advance,
    close: () => host.close(),
  };
}
