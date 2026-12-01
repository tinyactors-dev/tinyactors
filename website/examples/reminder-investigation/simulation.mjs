import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

const minute = 60_000;
const day = 24 * 60 * minute;
export const monitor = '/monitor';
export const report = '/monitor/report';
export const rerun = '/monitor/report?run=again';

const mailboxName = { staff: 'Staff', shared: 'Support Staff' };

function browserTab(id) {
  return { id, history: [monitor], index: 0, loaded: false };
}

export function compile(source, propertySource, policySource) {
  const sources = [
    { name: 'reminders.scxml', text: source },
    { name: 'reminder-property.scxml', text: propertySource },
  ];
  if (policySource) sources.push({ name: 'delivery-policy.scxml', text: policySource });
  return compileCharts(sources, { warningsAsErrors: true });
}

export async function createWorld(compiled, { useMailboxPolicy = false } = {}) {
  const clock = new SimulatedClock();
  clock.increment((4 * 60 + 11) * minute);
  const state = {
    browser: { open: true, tabs: [browserTab(1)], active: 1 },
    schedulerPaused: false,
    sharedStaffRecord: false,
    nextSchedule: clock.now + minute,
    job: null,
    runs: [],
    notices: { staff: [], shared: [] },
    sent: { staff: null, shared: null },
    activity: [],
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

  function deliver(recipient, run) {
    const address = mailboxName[recipient];
    state.notices[recipient].push({ time: clock.now, run });
    record('Mail', `Delivered a reminder to ${address} from run #${run}.`, run);
    property.send('notice.delivered', { recipient: address, day: Math.floor(clock.now / day), run });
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
              record('Monitor', `Run #${run.id} started (${run.origin}).`, run.id);
              break;
            }
            case 'report.blocked':
              record('Monitor', `Request skipped. Run #${state.job.run} is still in progress.`, state.job.run);
              break;
            case 'report.completed': {
              const run = state.runs.at(-1);
              run.finish = clock.now;
              state.job = null;
              record('Monitor', `Run #${run.id} finished.`, run.id);
              break;
            }
          }
        },
      },
      'urn:reminders:mail': {
        receive(send) {
          const { recipient, staffID } = send.data;
          const address = mailboxName[recipient];
          const today = Math.floor(clock.now / day);
          const run = state.runs.at(-1).id;
          if (policy) {
            policy.send('delivery.requested', { recipient, day: today, run });
            return;
          }
          const hasStaffRecord = staffID || state.sharedStaffRecord && recipient === 'shared';
          if (hasStaffRecord && state.sent[recipient] === today) {
            record('Recipients', `${address} already received a reminder today.`, run);
            return;
          }
          record('Recipients', hasStaffRecord ? `${address} has no reminder today.` : `${address} has no staff record.`, run);
          if (hasStaffRecord) state.sent[recipient] = today;
          deliver(recipient, run);
        },
      },
      'urn:reminders:delivery': {
        receive(send) {
          const { recipient, run, day: requestDay, previousDay } = send.data;
          const approved = send.event === 'delivery.approved';
          state.deliveryDecisions.push({ recipient, run, day: requestDay, previousDay, approved });
          if (approved) deliver(recipient, run);
          else record('Mail', `Skipped delivery to ${mailboxName[recipient]}. A reminder was already sent today.`, run);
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
          record('Property check', `${recipient} received a second reminder today from run #${run}.`, run);
        },
      },
    },
  });
  const property = host.spawn('reminder-property');
  const policy = useMailboxPolicy ? host.spawn('delivery-policy') : null;
  const actor = host.spawn('reminders');

  async function send(event) {
    actor.send(event);
    await host.idle();
  }

  async function load(tab) {
    tab.loaded = true;
    const path = tab.history[tab.index];
    const request = record('HTTP', `GET ${path}`);
    if (path === rerun) {
      await send('report.reopened');
      request.run = state.job.run;
    }
  }

  async function triggerSchedule(message) {
    const trigger = record('Scheduler', message);
    await send('report.scheduled');
    trigger.run = state.job.run;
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
        if (state.schedulerPaused) record('Scheduler', 'Daily report skipped while paused.');
        else await triggerSchedule('Daily report due.');
      }
    }
    clock.increment(until - clock.now);
  }

  await host.idle();
  await load(activeTab());
  return {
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
    toggleScheduler() {
      state.schedulerPaused = !state.schedulerPaused;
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
