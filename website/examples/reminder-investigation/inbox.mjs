import { compile, morning, restoredTabs, scenarios, simulate } from './simulation.mjs';

const observed = [15240, 36360, 36367];
const empty = { runs: [], report: [], shared: [], staff: [] };

function formatTime(seconds) {
  const hour = String(Math.floor(seconds / 3600)).padStart(2, '0');
  const minute = String(Math.floor(seconds / 60) % 60).padStart(2, '0');
  return `${hour}:${minute}`;
}

function textNode(tag, text) {
  const node = document.createElement(tag);
  node.textContent = text;
  return node;
}

export async function mount(element) {
  const response = await fetch(new URL('./reminders.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load the reminder chart');
  const chart = compile(await response.text());

  const panel = document.createElement('div');
  panel.className = 'reminder-demo';
  panel.innerHTML = `
    <div class="reminder-demo__evidence" aria-label="Incident evidence">
      <div><h3>Incident inbox</h3><span>Verify last month</span></div>
      <ul aria-label="When the three reminders arrived"></ul>
    </div>
    <div class="reminder-demo__story">
      <h3>Recreate the morning</h3>
      <p class="reminder-demo__status" role="status">Start with the daily schedule. It tells the Monitor app when to run its report.</p>
    </div>
    <div class="reminder-demo__map" aria-label="Simulated system">
      <div class="reminder-demo__triggers">
        <section class="reminder-demo__panel" data-schedule aria-label="Daily schedule">
          <h4>Daily schedule</h4>
          <div class="reminder-demo__scheduled">
            <time>04:12</time>
            <span>Monitor report<br><small>Every morning</small></span>
          </div>
          <button class="ta-btn ta-btn--primary" type="button" data-start>Start the morning run</button>
        </section>
        <section class="reminder-demo__panel reminder-demo__browser" aria-label="Staff browser" hidden>
          <div class="reminder-demo__address"><span></span> staff.example/monitor</div>
          <div class="reminder-demo__browser-body">
            <h4>Staff browser</h4>
            <p>Monitor page</p>
            <div class="reminder-demo__tab"><span>Saved tab</span><strong>Run again &amp; view report</strong></div>
            <button class="ta-btn ta-btn--primary" type="button" data-restore>Restore saved tab</button>
          </div>
        </section>
      </div>
      <div class="reminder-demo__route reminder-demo__incoming" hidden>
        <span data-schedule-route>Starts run <b aria-hidden="true">→</b></span>
        <span data-browser-route hidden>Requests rerun <b aria-hidden="true">→</b></span>
      </div>
      <section class="reminder-demo__panel reminder-demo__app" aria-label="Monitor app" hidden>
        <h4>Monitor app</h4>
        <p>Report runs</p>
        <ol aria-label="Report runs"></ol>
        <button class="ta-btn ta-btn--primary" type="button" data-finish>Finish the report</button>
        <button class="ta-btn ta-btn--primary" type="button" data-browser hidden>Open the staff browser</button>
        <section class="reminder-demo__lookups" aria-label="Recipient records" tabindex="-1" hidden>
          <h5>What the app checked before sending</h5>
          <dl></dl>
        </section>
      </section>
      <div class="reminder-demo__route reminder-demo__outgoing" hidden>
        <span>Sends reminder <b aria-hidden="true">→</b></span>
      </div>
      <div class="reminder-demo__inbox" hidden>
        <section class="reminder-demo__panel" aria-label="Simulated shared support inbox">
          <h4>Shared support inbox</h4>
          <div class="reminder-demo__mail-head"><span>Subject</span><span>Received</span></div>
          <ul aria-label="Simulated shared reminders"></ul>
          <button class="ta-btn ta-btn--secondary" type="button" data-inspect hidden>Why only this inbox?</button>
        </section>
        <section class="reminder-demo__panel reminder-demo__staff" aria-label="Simulated staff inbox" hidden>
          <h4>Staff inbox</h4>
          <ul aria-label="Simulated staff reminders"></ul>
        </section>
      </div>
    </div>
    <div class="reminder-demo__actions" hidden>
      <button class="ta-btn ta-btn--secondary" type="button" data-overlap>Try restoring during the morning run</button>
      <button class="ta-btn ta-btn--secondary" type="button" data-replay hidden>Replay both restores</button>
      <button class="ta-btn ta-btn--secondary" type="button" data-reset>Start over</button>
    </div>
  `;

  const select = selector => panel.querySelector(selector);
  const evidence = select('.reminder-demo__evidence ul');
  evidence.append(...observed.map(seconds => textNode('li', formatTime(seconds))));
  const status = select('[role="status"]');
  const browser = select('.reminder-demo__browser');
  const app = select('.reminder-demo__app');
  const inbox = select('.reminder-demo__inbox');
  const start = select('[data-start]');
  const finish = select('[data-finish]');
  const open = select('[data-browser]');
  const restore = select('[data-restore]');
  const inspect = select('[data-inspect]');
  const replay = select('[data-replay]');
  const overlap = select('[data-overlap]');
  const reset = select('[data-reset]');
  const lookups = select('.reminder-demo__lookups');
  const incoming = select('.reminder-demo__incoming');
  const outgoing = select('.reminder-demo__outgoing');
  const scheduleRoute = select('[data-schedule-route]');
  const browserRoute = select('[data-browser-route]');
  const actions = select('.reminder-demo__actions');
  const staff = select('.reminder-demo__staff');

  let inputs = [];
  let world = empty;
  let browserOpen = false;
  let showLookups = false;
  let busy = false;
  let signal = '';

  function show() {
    const latest = world.runs.at(-1);
    const copies = world.shared.length;
    const reruns = world.runs.filter(run => run.origin === 'reopened').length;
    const extra = copies > 1;
    const matching = copies === observed.length;
    const completed = latest?.finish != null;
    panel.dataset.signal = signal;
    app.hidden = !latest;
    incoming.hidden = app.hidden;
    browser.hidden = !browserOpen;
    browserRoute.hidden = !browserOpen;
    outgoing.hidden = copies === 0;
    inbox.hidden = outgoing.hidden;
    start.hidden = Boolean(latest);
    finish.hidden = !latest || completed || latest.origin === 'reopened';
    open.hidden = !completed || browserOpen;
    restore.hidden = reruns === restoredTabs.length;
    restore.textContent = reruns ? 'Restore the tab again' : 'Restore saved tab';
    inspect.hidden = !extra;
    inspect.setAttribute('aria-expanded', String(showLookups && extra));
    lookups.hidden = !showLookups || !extra;
    staff.hidden = !extra;
    actions.hidden = !latest;
    overlap.hidden = !extra && !world.report.some(entry => entry.action === 'blocked');
    replay.hidden = !matching;
    scheduleRoute.dataset.active = String(signal === 'report.scheduled');
    browserRoute.dataset.active = String(signal === 'report.reopened');
    outgoing.dataset.active = String(signal === 'report.finished');
    const flowButtons = [start, finish, open, restore, inspect, overlap, replay, reset];
    flowButtons.forEach(button => { button.disabled = busy; });

    app.querySelector('ol').replaceChildren(...world.runs.map(run => {
      const row = document.createElement('li');
      const origin = run.origin === 'scheduled' ? 'Daily schedule' : 'Restored tab';
      row.append(textNode('strong', origin), textNode('span',
        run.finish == null ? `${formatTime(run.start)} · Running` : `${formatTime(run.finish)} · Finished`));
      return row;
    }));
    inbox.querySelector('ul').replaceChildren(...world.shared.map((seconds, index) => {
      const row = document.createElement('li');
      if (index > 0) row.dataset.extra = 'true';
      row.append(textNode('strong', 'Verify last month'), textNode('time', formatTime(seconds)));
      return row;
    }));
    staff.querySelector('ul').replaceChildren(...world.staff.map(seconds => {
      const row = document.createElement('li');
      row.append(textNode('strong', 'Verify last month'), textNode('time', formatTime(seconds)));
      return row;
    }));

    if (!lookups.hidden) {
      // Inspect a completed rerun, including while another is in flight.
      const delivery = world.runs.filter(run => run.finish != null).at(-1).delivery;
      lookups.querySelector('dl').replaceChildren(
        textNode('dt', 'Staff recipient'), textNode('dd', delivery.staff.alreadySent ? 'Sent today. Skips this copy.' : 'No reminder sent today. Sends a copy.'),
        textNode('dt', 'Shared support inbox'), textNode('dd', delivery.shared.staffRecord ? 'Has a staff record.' : 'No staff record. Sends another copy.'),
      );
    }
  }

  async function run(next, message, { from = inputs.length, pause = 500 } = {}) {
    busy = true;
    show();
    try {
      const snapshots = await simulate(chart, next);
      inputs = next;
      if (!matchMedia('(prefers-reduced-motion: reduce)').matches) {
        for (let index = from; index < next.length - 1; index++) {
          world = snapshots[index];
          signal = next[index][1];
          show();
          await new Promise(resolve => setTimeout(resolve, pause));
        }
      }
      world = snapshots.at(-1);
      signal = next.at(-1)[1];
      status.textContent = message;
    } catch {
      status.textContent = 'The simulation did not finish. Try the action again.';
    } finally {
      busy = false;
      show();
    }
  }

  start.addEventListener('click', async () => {
    await run(morning.slice(0, 1), 'The schedule started the Monitor app’s report. Finish it to see where the reminder goes.');
    if (!finish.hidden) finish.focus();
  });
  finish.addEventListener('click', async () => {
    await run(morning, 'The app finished the report and sent one reminder to the shared inbox.');
    if (!open.hidden) open.focus({ preventScroll: true });
  });
  open.addEventListener('click', () => {
    browserOpen = true;
    status.textContent = 'The saved staff tab is on the rerun page. The team suspected that restoring this tab sent the extra reminders.';
    show();
    restore.focus();
  });
  restore.addEventListener('click', async () => {
    const index = world.runs.filter(run => run.origin === 'reopened').length;
    await run([...morning, ...restoredTabs.slice(0, index + 1).flat()], index === 0
      ? 'Restoring the tab made the Monitor app run again. The shared inbox got a second copy.'
      : 'The second restore produces three copies in the shared inbox, matching what the team saw.');
    if (restore.hidden && !inspect.hidden) inspect.focus();
    else restore.focus({ preventScroll: true });
  });
  inspect.addEventListener('click', () => {
    showLookups = !showLookups;
    show();
    if (showLookups) lookups.focus();
  });
  overlap.addEventListener('click', () => {
    showLookups = false;
    run(scenarios.overlap, 'The tab asked to rerun the report before it finished. The app blocked that request. The inbox has one copy.', { from: 0 });
  });
  replay.addEventListener('click', () => {
    showLookups = false;
    run(scenarios.reopen, 'The same schedule and tab restores produce the same three reminders.', { from: 0 });
  });
  reset.addEventListener('click', () => {
    inputs = [];
    world = empty;
    signal = '';
    browserOpen = false;
    showLookups = false;
    status.textContent = 'Start with the daily schedule. It tells the Monitor app when to run its report.';
    show();
    start.focus({ preventScroll: true });
  });
  show();
  element.prepend(panel);
}
