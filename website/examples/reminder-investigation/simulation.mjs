import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';
import { components, message, processors } from './system.mjs';

const minute = 60_000;
const day = 24 * 60 * minute;
export const monitor = '/monitor';
export const report = '/monitor/report';
export const rerun = '/monitor/report?run=again';

const mailboxName = { staff: 'Staff', shared: 'Support Staff' };

function browserTab(id) {
  return { id, history: [monitor], index: 0, loaded: false };
}

export function compile(sources) {
  return compileCharts(Object.entries(sources).map(([name, text]) => ({ name: `${name}.scxml`, text })), { warningsAsErrors: true });
}

export async function createWorld(compiled, { useMailboxPolicy = false, startMinute = 4 * 60 + 11 } = {}) {
  const clock = new SimulatedClock();
  clock.increment(startMinute * minute);
  const state = {
    browser: { open: true, tabs: [browserTab(1)], active: 1 },
    schedulerPaused: false,
    sharedStaffRecord: false,
    nextSchedule: (4 * 60 + 12) * minute,
    job: null,
    runs: [],
    notices: { staff: [], shared: [] },
    sent: { staff: null, shared: null },
    activity: [],
    messages: [],
    deliveryDecisions: [],
    property: { status: 'waiting' },
  };

  const browser = state.browser;
  let nextTab = 2;
  const activeTab = () => browser.tabs.find(tab => tab.id === browser.active);

  function record(service, message, run) {
    const event = { time: clock.now, service, message, run };
    state.activity.push(event);
    return event;
  }

  function exchange(event, data) {
    const transfer = { ...message(event, data), time: clock.now, run: data?.run };
    state.messages.push(transfer);
    return transfer;
  }

  function forward(event, data, actorEvent = event) {
    const transfer = exchange(event, data);
    actors[transfer.to].send(actorEvent, Object.keys(transfer.data).length ? transfer.data : undefined);
    return transfer;
  }

  function deliver(recipient, run) {
    const address = mailboxName[recipient];
    state.notices[recipient].push({ time: clock.now, run });
    record('Mail', `Delivered a reminder to ${address} from run #${run}.`, run);
    const data = { recipient: address, day: Math.floor(clock.now / day), run };
    forward('notice.delivered', data);
  }

  const host = new Host(compiled, {
    system: 'reminder-investigation',
    clock,
    ioProcessors: {
      [processors.report]: {
        receive(send) {
          const transfer = exchange(send.event, send.data ?? {});
          switch (send.event) {
            case 'report.started': {
              const run = { id: state.runs.length + 1, origin: send.data.origin, start: clock.now, finish: null };
              state.runs.push(run);
              transfer.run = run.id;
              state.job = { run: run.id, due: clock.now + 2 * minute };
              record('Monitor', `Run #${run.id} started (${run.origin}).`, run.id);
              break;
            }
            case 'report.blocked':
              transfer.run = state.job.run;
              record('Monitor', `Request skipped. Run #${state.job.run} is still in progress.`, state.job.run);
              break;
            case 'report.completed': {
              const run = state.runs.at(-1);
              run.finish = clock.now;
              transfer.run = run.id;
              state.job = null;
              record('Monitor', `Run #${run.id} finished.`, run.id);
              break;
            }
          }
        },
      },
      [processors.schedule]: {
        receive(send) {
          if (send.event === 'schedule.started') {
            forward('schedule.requested', {}, 'report.scheduled').run = state.job?.run ?? state.runs.length + 1;
          } else {
            exchange(send.event, send.data ?? {});
          }
        },
      },
      [processors.recipients]: {
        receive(send) {
          exchange(send.event, send.data).run = state.runs.at(-1).id;
          const { recipient, staffID } = send.data;
          const data = {
            recipient, run: state.runs.at(-1).id, day: Math.floor(clock.now / day),
            previousDay: state.sent[recipient],
            hasStaffRecord: Boolean(staffID || state.sharedStaffRecord && recipient === 'shared'),
          };
          forward('delivery.requested', data);
        },
      },
      [processors.staffDelivery]: {
        receive(send) {
          exchange(send.event, send.data);
          const { recipient, run, hasStaffRecord, day: requestDay } = send.data;
          const address = mailboxName[recipient];
          if (send.event === 'delivery.skipped') {
            record('Recipients', `${address} already received a reminder today.`, run);
            return;
          }
          record('Recipients', hasStaffRecord ? `${address} has no reminder today.` : `${address} has no staff record.`, run);
          if (hasStaffRecord) state.sent[recipient] = requestDay;
          deliver(recipient, run);
        },
      },
      [processors.inbox]: {
        receive(send) {
          exchange(send.event, send.data);
          const { recipient, run, day: requestDay, previousDay } = send.data;
          const approved = send.event === 'delivery.approved';
          const decision = { recipient, run, day: requestDay, previousDay, approved };
          exchange('delivery.decided', decision);
          state.deliveryDecisions.push(decision);
          if (approved) deliver(recipient, run);
          else record('Mail', `Skipped delivery to ${mailboxName[recipient]}. A reminder was already sent today.`, run);
        },
      },
      [processors.property]: {
        receive(send) {
          exchange(send.event, send.data ?? {});
          if (send.event === 'property.holding') {
            state.property = { status: 'holding' };
            return;
          }
          const { recipient, run } = send.data;
          state.property = { status: 'failed', recipient, run, time: clock.now };
          record('Property check', `${recipient} received a second reminder today from run #${run}.`, run);
        },
      },
    },
  });
  const actors = Object.fromEntries(Object.entries(components).filter(([, part]) => part.chart).map(([id, part]) => {
    const chart = id === 'delivery' && useMailboxPolicy ? 'delivery-policy' : part.chart;
    return [id, host.spawn(chart, { name: id })];
  }));
  const { scheduler } = actors;

  async function load(tab) {
    tab.loaded = true;
    const path = tab.history[tab.index];
    const request = record('HTTP', `GET ${path}`);
    if (path === rerun) {
      const transfer = forward('http.request', { path }, 'report.reopened');
      await host.idle();
      request.run = state.job.run;
      transfer.run = request.run;
    } else {
      exchange('http.request', { path });
    }
  }

  async function triggerSchedule(message) {
    const trigger = record('Scheduler', message);
    forward(message === 'Daily report due.' ? 'schedule.tick' : 'schedule.manual');
    await host.idle();
    trigger.run = state.job?.run;
  }

  async function advance(minutes) {
    const until = clock.now + minutes * minute;
    for (;;) {
      const finish = state.job?.due ?? Infinity;
      const next = Math.min(finish, state.nextSchedule);
      if (next > until) break;
      clock.increment(next - clock.now);
      if (finish === next) {
        forward('report.finished').run = state.job.run;
        await host.idle();
      }
      if (state.nextSchedule === next) {
        state.nextSchedule += day;
        if (state.schedulerPaused) {
          forward('schedule.tick');
          await host.idle();
          record('Scheduler', 'Daily report skipped while paused.');
        } else await triggerSchedule('Daily report due.');
      }
    }
    clock.increment(until - clock.now);
  }

  await host.idle();
  await load(activeTab());
  return {
    async inspect() {
      const pairs = await Promise.all(Object.entries(actors).map(async ([id, handle]) => [id, (await handle.state()).value]));
      return Object.fromEntries(pairs);
    },
    snapshot() {
      const tab = activeTab();
      return structuredClone({
        ...state,
        time: clock.now,
        browser: {
          ...browser,
          path: tab.history[tab.index],
          canBack: tab.index > 0,
          canForward: tab.index < tab.history.length - 1,
        },
      });
    },
    async navigate(path) {
      if (!browser.open) return;
      const tab = activeTab();
      if (path !== tab.history[tab.index]) {
        tab.history.splice(tab.index + 1, Infinity, path);
        tab.index += 1;
      }
      await load(tab);
    },
    async traverse(offset) {
      if (!browser.open) return;
      const tab = activeTab();
      const index = tab.index + offset;
      if (index < 0 || index >= tab.history.length) return;
      tab.index = index;
      await load(tab);
    },
    async newTab() {
      if (!browser.open) return;
      const tab = browserTab(nextTab++);
      browser.tabs.push(tab);
      browser.active = tab.id;
      await load(tab);
    },
    async selectTab(id) {
      if (!browser.open) return;
      const tab = browser.tabs.find(entry => entry.id === id);
      if (!tab) return;
      browser.active = tab.id;
      if (!tab.loaded) await load(tab);
    },
    async closeTab(id) {
      if (!browser.open) return;
      const index = browser.tabs.findIndex(tab => tab.id === id);
      if (index < 0) return;
      browser.tabs.splice(index, 1);
      if (browser.tabs.length === 0) {
        const tab = browserTab(nextTab++);
        browser.tabs.push(tab);
        browser.active = tab.id;
        browser.open = false;
      } else if (browser.active === id) {
        const tab = browser.tabs[Math.min(index, browser.tabs.length - 1)];
        browser.active = tab.id;
        if (!tab.loaded) await load(tab);
      }
    },
    closeBrowser() {
      browser.open = false;
      for (const tab of browser.tabs) tab.loaded = false;
    },
    async openBrowser() {
      if (browser.open) return;
      browser.open = true;
      await load(activeTab());
    },
    async toggleScheduler() {
      forward('schedule.toggle');
      await host.idle();
      state.schedulerPaused = (await scheduler.state()).value === 'paused';
      record('Scheduler', state.schedulerPaused ? 'Daily schedule paused.' : 'Daily schedule resumed.');
    },
    runSchedule: () => triggerSchedule('Manual run requested.'),
    toggleSharedStaffRecord() {
      state.sharedStaffRecord = !state.sharedStaffRecord;
      if (!state.sharedStaffRecord) state.sent.shared = null;
      record('Recipients', state.sharedStaffRecord ? 'Linked Support Staff to a staff record.' : 'Removed the Support Staff record.');
    },
    advance,
    close: () => host.close(),
  };
}
