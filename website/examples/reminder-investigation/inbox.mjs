import { mountMessages } from './messages.mjs';
import { mountCanvas } from './canvas.mjs';
import { mountZoom } from './zoom.mjs';
import { readCharts } from './system.mjs';
import { compile, createWorld, monitor, report, rerun } from './simulation.mjs';

const day = 86_400_000;

function timeLabel(time) {
  const hour = String(Math.floor(time / 3_600_000) % 24).padStart(2, '0');
  const minute = String(Math.floor(time / 60_000) % 60).padStart(2, '0');
  const date = Math.floor(time / day) + 1;
  return date === 1 ? `${hour}:${minute}` : `Day ${date} · ${hour}:${minute}`;
}

function textNode(tag, text) {
  const node = document.createElement(tag);
  node.textContent = text;
  return node;
}

export async function mount(element) {
  const sources = await readCharts(async name => {
    const response = await fetch(new URL(name, import.meta.url));
    if (!response.ok) throw new Error(`Could not load ${name}`);
    return response.text();
  });
  const chart = compile(sources);
  const startMinute = 4 * 60 + 9;
  let world = await createWorld(chart, { startMinute });
  let actorStates = await world.inspect();
  let mailbox = 'shared';
  let selectedRun = '';
  let running = false;
  let untilReportFinishes = false;
  let timer = null;
  let pending = Promise.resolve();

  const panel = document.createElement('div');
  panel.className = 'reminder-demo';
  panel.innerHTML = `
    <div class="reminder-demo__clock">
      <time aria-label="Simulated time"></time>
      <button class="ta-btn ta-btn--secondary" type="button" data-play>Play</button>
      <button class="ta-btn ta-btn--secondary" type="button" data-advance="1">+1 min</button>
      <button class="ta-btn ta-btn--secondary" type="button" data-advance="60">+1 hr</button>
      <button class="ta-btn ta-btn--secondary" type="button" data-reset>Reset</button>
    </div>
    <div class="reminder-demo__scene">
    <div class="reminder-zoom">
    <nav class="reminder-zoom__path" aria-label="Canvas location"></nav>
    <section class="reminder-canvas" aria-label="System map" data-view="system">
      <section class="reminder-canvas__node reminder-canvas__schedule" aria-label="Daily schedule" data-node="scheduler">
        <time data-schedule-clock></time>
        <div><h3>Daily schedule</h3><span data-schedule-state></span></div>
        <button type="button" class="reminder-canvas__action" data-open-view="scheduler" aria-label="Open scheduler">Open</button>
      </section>
      <section class="reminder-canvas__node reminder-canvas__browser" aria-label="Staff browser" data-node="browser">
        <header><h3><button class="reminder-canvas__node-link" type="button" data-open-view="browser">Staff browser</button></h3></header>
          <div class="reminder-demo__desktop" hidden>
            <button type="button" class="ta-btn ta-btn--primary" data-open>Open browser</button>
          </div>
          <div class="reminder-demo__browser">
            <div class="reminder-demo__browser-bar">
              <div class="reminder-demo__browser-tabs" role="group" aria-label="Browser tabs"></div>
              <button type="button" data-new-tab aria-label="New tab" title="New tab">+</button>
              <button type="button" data-close aria-label="Close browser" title="Close browser">×</button>
            </div>
            <div class="reminder-demo__chrome">
              <button type="button" data-back aria-label="Back" title="Back">←</button>
              <button type="button" data-forward aria-label="Forward" title="Forward">→</button>
              <button type="button" data-home aria-label="Browser home" title="Browser home">⌂</button>
              <button type="button" data-reload aria-label="Reload page" title="Reload page">↻</button>
              <span class="reminder-demo__address"></span>
            </div>
            <div class="reminder-demo__page">
              <h3 data-page-title>Monitor</h3>
              <p data-current-report></p>
              <dl class="reminder-demo__report" hidden>
                <dt>Report run</dt><dd data-run></dd>
                <dt>Generated at</dt><dd data-generated></dd>
              </dl>
              <button type="button" data-report>View latest report</button>
              <button type="button" class="ta-btn ta-btn--primary" data-rerun>Run report</button>
              <button type="button" class="reminder-demo__jump-messages" data-jump-messages hidden>Follow messages</button>
            </div>
          </div>
      </section>
      <section class="reminder-canvas__node reminder-canvas__server" aria-label="Monitor server" data-node="monitor">
        <button class="reminder-canvas__entry" type="button" data-open-view="server">
          <strong>Monitor</strong><span>Report server</span><span data-server-status></span>
        </button>
      </section>
      <section class="reminder-demo__inbox reminder-canvas__node" aria-label="Mail inbox" data-node="inbox">
        <header><h3><button class="reminder-canvas__node-link" type="button" data-open-view="inbox">Mail inbox</button></h3><span data-inbox-count></span></header>
        <div class="reminder-demo__mailboxes" aria-label="Mailboxes" role="group">
          <button type="button" aria-pressed="true" data-mailbox="shared">Support Staff</button>
          <button type="button" aria-pressed="false" data-mailbox="staff">Staff</button>
        </div>
        <p data-empty>This inbox is empty.</p>
        <ol aria-label="Reminders" aria-live="polite"></ol>
      </section>
    </section>
    <section data-view="server" class="reminder-zoom__room" aria-label="Inside Monitor" hidden>
      <h3>Inside Monitor</h3>
      <div class="reminder-zoom__network" data-server-network></div>
      <details class="reminder-demo__activity" aria-label="Backend activity">
        <summary>Report activity</summary>
        <div class="reminder-demo__activity-heading">
          <label>Report run <select data-run-filter><option value="">All runs</option></select></label>
        </div>
        <ol></ol>
      </details>
    </section>
    <section data-view="scheduler" class="reminder-zoom__room reminder-zoom__focused" aria-label="Scheduler" hidden>
      <h3>Daily schedule</h3><p data-schedule></p>
      <div class="reminder-demo__service-actions">
        <button class="ta-btn ta-btn--secondary" type="button" data-run-now>Run now</button>
        <button class="ta-btn ta-btn--secondary" type="button" data-toggle-scheduler></button>
      </div>
      <div data-chart-room="scheduler"></div>
    </section>
    <section data-view="browser" class="reminder-zoom__room reminder-zoom__focused" aria-label="Inside the staff browser" hidden></section>
    <section data-view="inbox" class="reminder-zoom__room reminder-zoom__focused" aria-label="Inside the mail inbox" hidden>
      <button class="reminder-canvas__action" type="button" data-open-view="property">Property check</button>
    </section>
    <section data-view="worker" class="reminder-zoom__room reminder-zoom__focused" aria-label="Report worker" hidden>
      <h3>Report worker</h3><p data-job></p>
    </section>
    <section data-view="recipients" class="reminder-zoom__room reminder-zoom__focused" aria-label="Recipient records" hidden>
      <h3>Recipient records</h3>
      <dl><dt>Staff</dt><dd data-staff></dd><dt>Support Staff</dt><dd data-shared-record></dd></dl>
      <button class="ta-btn ta-btn--secondary" type="button" data-toggle-record></button>
    </section>
    <section data-view="monitor" class="reminder-zoom__room reminder-zoom__focused" aria-label="Report workflow" hidden>
      <h3>Report workflow</h3><div data-chart-room="monitor"></div>
    </section>
    <section data-view="delivery" class="reminder-zoom__room reminder-zoom__focused" aria-label="Delivery rule" hidden>
      <h3>Delivery rule</h3><p data-delivery></p><div data-chart-room="delivery"></div>
    </section>
    <section data-view="property" class="reminder-zoom__room reminder-zoom__focused" aria-label="Reminder property check" hidden>
      <h3>At most one reminder per inbox per day</h3><div data-chart-room="property"></div>
    </section>
    </div>
    <section class="reminder-demo__messages" aria-label="Messages">
      <header><h3>Messages</h3><span data-message-run></span></header>
      <p data-message-empty>Run a report to see where each request goes.</p>
      <ol aria-label="Message sequence" tabindex="-1"></ol>
      <button type="button" class="reminder-canvas__action" data-all-messages hidden>Show all activity</button>
    </section>
    </div>
    <section class="reminder-demo__property" hidden aria-label="Property check" data-check>
      <h3>At most one reminder per inbox per day</h3>
      <div role="status" aria-atomic="true"><strong data-check-label></strong><span data-check-details></span></div>
    </section>
  `;

  const select = selector => panel.querySelector(selector);
  const mailboxButtons = Array.from(panel.querySelectorAll('[data-mailbox]'));

  const propertyPanel = select('[data-check]');
  const checkLabel = select('[data-check-label]');
  const checkDetails = select('[data-check-details]');

  function showProperty(property) {
    if (propertyPanel.dataset.status === property.status) return;
    propertyPanel.dataset.status = property.status;
    propertyPanel.hidden = property.status !== 'failed';
    checkLabel.textContent = {
      waiting: 'Waiting for first delivery',
      holding: 'Holding so far',
      failed: 'Property failed',
    }[property.status];
    checkDetails.textContent = property.status === 'failed'
      ? `${property.recipient} received a second reminder at ${timeLabel(property.time)} from run #${property.run}.`
      : '';
  }

  const tabStrip = select('.reminder-demo__browser-tabs');
  const runFilter = select('[data-run-filter]');
  const zoom = mountZoom(select('.reminder-zoom'));
  const showCanvas = mountCanvas(select('.reminder-zoom'), sources);
  const showMessages = mountMessages(select('.reminder-demo__messages'), timeLabel);

  let shownTabs;
  let shownNotices;

  function showBrowserTabs(browser) {
    const key = JSON.stringify([browser.tabs, browser.active]);
    if (key === shownTabs) return;
    shownTabs = key;
    const groups = browser.tabs.map(tab => {
      const current = tab.history[tab.index];
      const label = current === monitor ? 'Monitor' : 'Monitor report';
      const group = document.createElement('span');
      const activate = textNode('button', label);
      activate.type = 'button';
      activate.dataset.browserTab = tab.id;
      activate.setAttribute('aria-label', `Tab ${tab.id}: ${label}`);
      activate.setAttribute('aria-pressed', String(tab.id === browser.active));
      activate.addEventListener('click', async () => {
        await apply(() => world.selectTab(tab.id));
        focusBrowserTab();
      });
      const close = textNode('button', '×');
      close.type = 'button';
      close.setAttribute('aria-label', `Close tab ${tab.id}`);
      close.addEventListener('click', async () => {
        await apply(() => world.closeTab(tab.id));
        focusBrowserTab();
      });
      group.append(activate, close);
      return group;
    });
    tabStrip.replaceChildren(...groups);
  }

  function focusBrowserTab() {
    const browser = world.snapshot().browser;
    const target = browser.open ? select(`[data-browser-tab="${browser.active}"]`) : select('[data-open]');
    target.focus();
  }
  function show() {
    const state = world.snapshot();
    const browser = state.browser;
    const latest = state.runs.findLast(run => run.finish !== null);
    const notices = state.notices[mailbox];
    showProperty(state.property);
    showCanvas(state, actorStates);
    showMessages(state, selectedRun, mailbox);
    select('[data-all-messages]').hidden = !selectedRun;
    select('[data-jump-messages]').hidden = !selectedRun;
    const count = notices.length;
    select('[data-inbox-count]').textContent = `${count} ${count === 1 ? 'message' : 'messages'}`;
    select('[data-schedule-clock]').textContent = timeLabel(state.nextSchedule);
    select('[data-schedule-state]').textContent = state.schedulerPaused ? 'Paused' : 'Next report';
    select('[data-server-status]').textContent = state.job
      ? `Running report #${state.job.run}`
      : latest ? `Report #${latest.id} finished at ${timeLabel(latest.finish)}` : 'Waiting for a report';
    showBrowserTabs(browser);
    select('[data-back]').disabled = !browser.canBack;
    select('[data-forward]').disabled = !browser.canForward;
    select('.reminder-demo__clock time').textContent = timeLabel(state.time);
    select('[data-play]').textContent = running ? 'Pause' : 'Play';
    select('.reminder-demo__desktop').hidden = browser.open;
    select('.reminder-demo__browser').hidden = !browser.open;
    select('.reminder-demo__address').textContent = `staff.example${browser.path}`;
    select('[data-page-title]').textContent = browser.path === monitor ? 'Monitor' : 'Monitor report';
    select('[data-report]').hidden = !latest || browser.path === report;
    select('[data-rerun]').textContent = latest ? 'Run again & view report' : 'Run report';
    select('[data-current-report]').textContent = state.job
      ? 'The report is running.'
      : latest ? 'Latest daily report' : 'No report is available yet.';
    select('.reminder-demo__report').hidden = !latest || browser.path === monitor;
    if (latest) {
      select('[data-run]').textContent = `#${latest.id}`;
      select('[data-generated]').textContent = timeLabel(latest.finish);
    }

    select('[data-schedule]').textContent = state.schedulerPaused
      ? 'Daily schedule paused'
      : `Next daily report at ${timeLabel(state.nextSchedule)}`;
    select('[data-toggle-scheduler]').textContent = state.schedulerPaused ? 'Resume schedule' : 'Pause schedule';
    select('[data-job]').textContent = state.job
      ? `Run #${state.job.run} in progress · due at ${timeLabel(state.job.due)}`
      : 'Idle';
    const today = Math.floor(state.time / day);
    select('[data-staff]').textContent = state.sent.staff === today ? 'Reminder sent today' : 'No reminder today';
    select('[data-shared-record]').textContent = !state.sharedStaffRecord ? 'No staff record'
      : state.sent.shared === today ? 'Reminder sent today' : 'No reminder today';
    select('[data-toggle-record]').textContent = state.sharedStaffRecord ? 'Remove support staff record' : 'Add support staff record';

    select('[data-delivery]').textContent = `${state.notices.shared.length} to Support Staff · ${state.notices.staff.length} to Staff`;

    if (runFilter.options.length !== state.runs.length + 1) {
      runFilter.replaceChildren(new Option('All runs', ''), ...state.runs.map(run => new Option(`Run #${run.id}`, run.id)));
    }
    runFilter.value = selectedRun;
    const events = state.activity.filter(event => !selectedRun || event.run === Number(selectedRun)).map(event => {
      const row = textNode('li', '');
      row.append(textNode('time', timeLabel(event.time)), textNode('strong', event.service), textNode('span', event.message));
      return row;
    });
    select('.reminder-demo__activity ol').replaceChildren(...events.reverse());

    for (const button of mailboxButtons) button.setAttribute('aria-pressed', String(button.dataset.mailbox === mailbox));
    select('[data-empty]').hidden = notices.length > 0;
    const noticeKey = JSON.stringify([mailbox, notices]);
    if (noticeKey !== shownNotices) {
      shownNotices = noticeKey;
      const mail = notices.map(notice => {
        const row = textNode('li', '');
        const trace = textNode('button', `Report run #${notice.run}`);
        trace.type = 'button';
        trace.addEventListener('click', () => {
          selectedRun = String(notice.run);
          show();
          select('[data-all-messages]').focus();
        });
        row.append(textNode('strong', 'Verify last month'), textNode('time', timeLabel(notice.time)), trace);
        if (state.property.status === 'failed' && state.property.recipient === (mailbox === 'shared' ? 'Support Staff' : 'Staff')
            && state.property.run === notice.run) {
          row.dataset.duplicate = 'true';
          row.append(textNode('small', 'Duplicate reminder'));
        }
        return row;
      });
      select('.reminder-demo__inbox ol').replaceChildren(...mail.reverse());
    }
  }

  function apply(action) {
    pending = pending.then(async () => {
      await action();
      actorStates = await world.inspect();
      show();
    });
    return pending;
  }

  select('[data-jump-messages]').addEventListener('click', () => select('.reminder-demo__messages ol').focus());
  select('[data-all-messages]').addEventListener('click', () => {
    selectedRun = '';
    show();
    select('.reminder-demo__messages ol').focus();
  });
  function tick() {
    timer = setTimeout(async () => {
      await apply(async () => {
        await world.advance(1);
        if (untilReportFinishes && !world.snapshot().job) pause();
      });
      if (running) tick();
    }, 850);
  }

  function pause() {
    clearTimeout(timer);
    running = false;
    untilReportFinishes = false;
  }

  select('[data-play]').addEventListener('click', () => {
    if (running) pause();
    else {
      running = true;
      tick();
    }
    show();
  });
  for (const button of panel.querySelectorAll('[data-advance]')) {
    button.addEventListener('click', () => apply(() => world.advance(Number(button.dataset.advance))));
  }
  for (const button of mailboxButtons) {
    button.addEventListener('click', () => {
      mailbox = button.dataset.mailbox;
      show();
    });
  }

  select('[data-reset]').addEventListener('click', async () => {
    pause();
    await apply(async () => {
      world.close();
      world = await createWorld(chart, { startMinute });
      mailbox = 'shared';
      selectedRun = '';
      zoom('system', null, false);
    });
  });

  const desktop = select('[data-open]');
  const home = select('[data-home]');
  desktop.addEventListener('click', async () => {
    await apply(() => world.openBrowser());
    home.focus();
  });
  select('[data-close]').addEventListener('click', async () => {
    await apply(() => world.closeBrowser());
    desktop.focus();
  });
  select('[data-new-tab]').addEventListener('click', async () => {
    await apply(() => world.newTab());
    focusBrowserTab();
  });
  select('[data-back]').addEventListener('click', () => apply(() => world.traverse(-1)));
  select('[data-forward]').addEventListener('click', () => apply(() => world.traverse(1)));
  select('[data-run-now]').addEventListener('click', () => apply(() => world.runSchedule()));
  select('[data-toggle-scheduler]').addEventListener('click', () => apply(() => world.toggleScheduler()));
  select('[data-toggle-record]').addEventListener('click', () => apply(() => world.toggleSharedStaffRecord()));
  runFilter.addEventListener('change', () => {
    selectedRun = runFilter.value;
    show();
  });
  home.addEventListener('click', () => apply(() => world.navigate(monitor)));
  select('[data-reload]').addEventListener('click', () => apply(() => world.navigate(world.snapshot().browser.path)));
  select('[data-report]').addEventListener('click', async () => {
    await apply(() => world.navigate(report));
    home.focus();
  });
  select('[data-rerun]').addEventListener('click', () => apply(async () => {
    await world.navigate(rerun);
    const job = world.snapshot().job;
    selectedRun = String(job.run);
    if (!running) {
      running = true;
      untilReportFinishes = true;
      tick();
    }
  }));

  element.replaceChildren(panel);
  show();
}
